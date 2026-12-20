/* PTY, Windows: ConPTY (Windows 10 1809 and later).
 *
 * ConPTY needs synchronous pipes, so output is read on a thread of its own and
 * handed to the core loop through a uv_async. The process exit is watched with
 * a wait callback. ClosePseudoConsole can block until the output is drained,
 * so it runs on a thread too, while the reader keeps draining. Input is written
 * by a thread of its own as well (WriteFile blocks while ConPTY is not reading, C2). */
#ifdef _WIN32
#include "os/pty.h"
#include "base/app.h"
#include "os/env.h"
#include "base/util.h"
#include "os/fs.h"
#include "os/win32.h"
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* older mingw-w64 headers (Ubuntu 24.04's) have no ConPTY declarations; the functions are loaded at run time anyway */
#ifndef PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE
typedef VOID *HPCON;
#define PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE ProcThreadAttributeValue(22, FALSE, TRUE, FALSE)
#endif

typedef HRESULT (WINAPI *create_pc_fn)(COORD, HANDLE, HANDLE, DWORD, HPCON *);
typedef HRESULT (WINAPI *resize_pc_fn)(HPCON, COORD);
typedef void (WINAPI *close_pc_fn)(HPCON);

typedef struct chunk { struct chunk *next; size_t len; char data[]; } chunk;

struct yc_pty {
    uv_async_t async;
    yc_pty_handlers h;
    void *u;
    HPCON pc;
    HANDLE in_wr, out_rd, process, job, wait, reader, writer;
    uv_mutex_t lock;
    uv_cond_t resume;             /* the reader waits on it while paused */
    uv_cond_t input;              /* the writer waits on it for input (or the end) */
    chunk *head, *tail;
    chunk *in_head, *in_tail;     /* under lock: input for the writer, in_bytes of it (at most YC_PTY_INPUT_MAX) */
    size_t in_bytes;
    bool in_stop;                 /* under lock: the writer ends */
    bool eof, exited, closing, finished;
    bool stuck;                   /* a reader or writer thread did not end in time: p (its lock, its input) is never freed */
    bool paused;                  /* under lock: the reader stops (yc_pty_pause); never while ending, ConPTY must be drained */
    bool command;                 /* a command line run (a run configuration): busy while it runs */
    DWORD status;
};

static create_pc_fn p_create;
static resize_pc_fn p_resize;
static close_pc_fn p_close;

static bool load_conpty(void) {
    if (p_create) return true;
    HMODULE k = GetModuleHandleW(L"kernel32.dll");
    p_create = (create_pc_fn)(void *)GetProcAddress(k, "CreatePseudoConsole");
    p_resize = (resize_pc_fn)(void *)GetProcAddress(k, "ResizePseudoConsole");
    p_close = (close_pc_fn)(void *)GetProcAddress(k, "ClosePseudoConsole");
    return p_create && p_resize && p_close;
}

static DWORD WINAPI reader_main(void *arg) {
    yc_pty *p = arg;
    char buf[16384];
    DWORD n;
    for (;;) {
        uv_mutex_lock(&p->lock);
        while (p->paused) uv_cond_wait(&p->resume, &p->lock);
        uv_mutex_unlock(&p->lock);
        if (!ReadFile(p->out_rd, buf, sizeof buf, &n, NULL) || !n) break;
        chunk *c = malloc(sizeof *c + n);
        c->next = NULL;
        c->len = n;
        memcpy(c->data, buf, n);
        uv_mutex_lock(&p->lock);
        if (p->tail) p->tail->next = c; else p->head = c;
        p->tail = c;
        uv_mutex_unlock(&p->lock);
        uv_async_send(&p->async);
    }
    uv_mutex_lock(&p->lock);
    p->eof = true;
    uv_mutex_unlock(&p->lock);
    uv_async_send(&p->async);
    return 0;
}

/* the input queue, written in order; a write that fails (the console gone) ends it */
static DWORD WINAPI writer_main(void *arg) {
    yc_pty *p = arg;
    for (;;) {
        uv_mutex_lock(&p->lock);
        while (!p->in_head && !p->in_stop) uv_cond_wait(&p->input, &p->lock);
        if (p->in_stop) { uv_mutex_unlock(&p->lock); break; }
        chunk *c = p->in_head;
        p->in_head = c->next;
        if (!p->in_head) p->in_tail = NULL;
        p->in_bytes -= c->len;
        uv_mutex_unlock(&p->lock);
        const char *d = c->data;
        size_t left = c->len;
        DWORD n;
        bool ok = true;
        while (left && (ok = WriteFile(p->in_wr, d, (DWORD)left, &n, NULL) && n)) { d += n; left -= n; }
        free(c);
        if (!ok) break;
    }
    return 0;
}

static void unpause(yc_pty *p) {   /* under lock */
    p->paused = false;
    uv_cond_signal(&p->resume);
}

static void CALLBACK on_process_exit(void *arg, BOOLEAN timed_out) {
    yc_pty *p = arg;
    uv_mutex_lock(&p->lock);
    p->exited = true;
    unpause(p);   /* ClosePseudoConsole waits for the output to be read */
    uv_mutex_unlock(&p->lock);
    uv_async_send(&p->async);
}

static DWORD WINAPI closer_main(void *arg) {
    HPCON pc = arg;
    p_close(pc);
    return 0;
}

static void on_closed(uv_handle_t *h) {
    yc_pty *p = h->data;
    if (p->stuck) return;   /* a thread may still take p->lock, read p->in_head: kept (a leak, said in finish) */
    uv_cond_destroy(&p->input);
    uv_cond_destroy(&p->resume);
    uv_mutex_destroy(&p->lock);
    free(p);
}

static void finish(yc_pty *p) {
    if (p->finished) return;
    p->finished = true;
    if (p->wait) UnregisterWaitEx(p->wait, INVALID_HANDLE_VALUE);
    DWORD code = (DWORD)-1;
    if (p->process) { GetExitCodeProcess(p->process, &code); CloseHandle(p->process); }
    bool reader_on = false, writer_on = false;   /* a thread not ended in time: what it uses is not freed under it */
    if (p->reader) { reader_on = WaitForSingleObject(p->reader, 2000) != WAIT_OBJECT_0; CloseHandle(p->reader); }
    if (p->writer) {   /* told to end; one stuck in WriteFile is cancelled */
        uv_mutex_lock(&p->lock);
        p->in_stop = true;
        uv_cond_signal(&p->input);
        uv_mutex_unlock(&p->lock);
        if (WaitForSingleObject(p->writer, 200) != WAIT_OBJECT_0) { CancelSynchronousIo(p->writer); writer_on = WaitForSingleObject(p->writer, 2000) != WAIT_OBJECT_0; }
        CloseHandle(p->writer);
    }
    p->stuck = reader_on || writer_on;
    if (p->stuck) fprintf(stderr, "%s: a terminal's %s thread did not end; its state is kept\n", YC_APP.id, reader_on ? "reader" : "writer");
    if (!writer_on) {
        for (chunk *c = p->in_head, *n; c; c = n) { n = c->next; free(c); }
        p->in_head = p->in_tail = NULL;
    }
    if (p->out_rd && !reader_on) CloseHandle(p->out_rd);   /* (a handle closed under a thread may be the next one's) */
    if (p->in_wr && !writer_on) CloseHandle(p->in_wr);
    if (p->job) CloseHandle(p->job);
    uv_mutex_lock(&p->lock);   /* (a reader still on appends to it) */
    chunk *out = p->head;
    p->head = p->tail = NULL;
    uv_mutex_unlock(&p->lock);
    for (chunk *c = out, *n; c; c = n) { n = c->next; free(c); }
    if (p->h.on_exit) p->h.on_exit(p, (int)code, p->u);
    uv_close((uv_handle_t *)&p->async, on_closed);
}

static void on_async(uv_async_t *a) {
    yc_pty *p = a->data;
    uv_mutex_lock(&p->lock);
    chunk *list = p->head;
    p->head = p->tail = NULL;
    bool exited = p->exited, eof = p->eof;
    uv_mutex_unlock(&p->lock);
    for (chunk *c = list, *n; c; c = n) {
        n = c->next;
        if (p->h.on_data && !p->closing) p->h.on_data(p, c->data, c->len, p->u);
        free(c);
    }
    if (exited && !p->closing) {
        /* the shell is gone: close the console, the reader then sees EOF */
        p->closing = true;
        HANDLE t = CreateThread(NULL, 0, closer_main, p->pc, 0, NULL);
        if (t) CloseHandle(t);
    }
    if (eof && (exited || p->closing)) finish(p);
}

char *yc_pty_default_shell(void) {
    const char *names[] = { "pwsh.exe", "powershell.exe", NULL };
    for (int i = 0; names[i]; i++) { char *s = yc_env_which(names[i]); if (s) return s; }
    const char *comspec = yc_env_get("COMSPEC");
    return yc_strdup(comspec ? comspec : "C:\\Windows\\System32\\cmd.exe");
}

static bool listed(char **v, int n, const char *path) {
    for (int i = 0; i < n; i++) if (!_stricmp(v[i], path)) return true;
    return false;
}

static void add_shell(char **v, int *n, char *path) {   /* takes path */
    if (path && *n < YC_PTY_SHELLS && !listed(v, *n, path) && yc_fs_exists(path)) v[(*n)++] = path;
    else free(path);
}

char *yc_pty_shells(void) {
    char *v[YC_PTY_SHELLS];
    int n = 0;
    v[n++] = yc_pty_default_shell();
    add_shell(v, &n, yc_env_which("pwsh.exe"));
    add_shell(v, &n, yc_env_which("powershell.exe"));
    const char *comspec = yc_env_get("COMSPEC");
    add_shell(v, &n, yc_strdup(comspec ? comspec : "C:\\Windows\\System32\\cmd.exe"));
    const char *pf = yc_env_get("ProgramFiles");   /* Git for Windows' bash: rarely on the PATH */
    add_shell(v, &n, yc_printf("%s\\Git\\bin\\bash.exe", pf ? pf : "C:\\Program Files"));
    add_shell(v, &n, yc_env_which("bash.exe"));
    add_shell(v, &n, yc_env_which("wsl.exe"));
    add_shell(v, &n, yc_env_which("nu.exe"));
    yc_buf b = { 0 };
    for (int i = 0; i < n; i++) { yc_buf_append(&b, v[i], strlen(v[i])); yc_buf_append(&b, "\n", 1); free(v[i]); }
    yc_buf_append(&b, "", 1);
    return b.p;
}

yc_pty *yc_pty_open(uv_loop_t *loop, const char *cwd, char **env, char **extra_env, const char *shell_in, const char *command, int cols, int rows,
                    const yc_pty_handlers *h, void *u, char **err) {
    if (!load_conpty()) { if (err) *err = yc_strdup("The terminal needs Windows 10 version 1809 or later."); return NULL; }
    HANDLE in_rd = NULL, in_wr = NULL, out_rd = NULL, out_wr = NULL;
    if (!CreatePipe(&in_rd, &in_wr, NULL, 0) || !CreatePipe(&out_rd, &out_wr, NULL, 0)) {
        if (err) *err = yc_strdup("Could not create the terminal's pipes.");
        return NULL;
    }
    HPCON pc;
    COORD size = { (SHORT)(cols > 0 ? cols : 80), (SHORT)(rows > 0 ? rows : 24) };
    if (FAILED(p_create(size, in_rd, out_wr, 0, &pc))) {
        CloseHandle(in_rd); CloseHandle(in_wr); CloseHandle(out_rd); CloseHandle(out_wr);
        if (err) *err = yc_strdup("CreatePseudoConsole failed.");
        return NULL;
    }
    /* the console owns its ends now */
    CloseHandle(in_rd);
    CloseHandle(out_wr);
    SIZE_T asz = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &asz);
    LPPROC_THREAD_ATTRIBUTE_LIST attrs = malloc(asz);
    InitializeProcThreadAttributeList(attrs, 1, 0, &asz);
    UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, pc, sizeof pc, NULL, NULL);
    STARTUPINFOEXW si;
    memset(&si, 0, sizeof si);
    si.StartupInfo.cb = sizeof si;
    /* no inherited std handles: the child talks to the pseudo console only */
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.lpAttributeList = attrs;
    char *shell = shell_in && *shell_in ? yc_strdup(shell_in) : yc_pty_default_shell();
    const char *base = strrchr(shell, '\\');
    bool is_cmd = base && !_stricmp(base + 1, "cmd.exe");
    char *argv[6] = { shell, NULL };
    if (command && is_cmd) { argv[1] = "/d"; argv[2] = "/c"; argv[3] = (char *)command; }   /* a run configuration's command line */
    else if (command) { argv[1] = "-NoLogo"; argv[2] = "-Command"; argv[3] = (char *)command; }
    wchar_t *cmd = yc_command_line(argv), *wcwd = yc_wide(cwd);
    char term_program[64];
    yc_snprintf(term_program, sizeof term_program, "TERM_PROGRAM=%s", YC_APP.id);
    char *extra[40] = { "TERM=xterm-256color", "COLORTERM=truecolor", term_program, NULL };
    for (int i = 0, k = 3; extra_env && extra_env[i] && k < 39; i++) extra[k++] = extra_env[i];
    wchar_t *wenv = yc_env_block(extra);
    (void)env;
    PROCESS_INFORMATION pi;
    BOOL ok = CreateProcessW(NULL, cmd, NULL, NULL, FALSE, EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED,
                             wenv, wcwd, &si.StartupInfo, &pi);
    DeleteProcThreadAttributeList(attrs);
    free(attrs); free(cmd); free(wcwd); free(wenv); free(shell);
    if (!ok) {
        p_close(pc);
        CloseHandle(in_wr); CloseHandle(out_rd);
        if (err) *err = yc_strdup("Could not start the shell.");
        return NULL;
    }
    yc_pty *p = calloc(1, sizeof *p);
    p->h = *h;
    p->u = u;
    p->command = command != NULL;
    p->pc = pc;
    p->in_wr = in_wr;
    p->out_rd = out_rd;
    p->process = pi.hProcess;
    p->job = yc_kill_job();
    if (p->job) AssignProcessToJobObject(p->job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    uv_mutex_init(&p->lock);
    uv_cond_init(&p->resume);
    uv_cond_init(&p->input);
    uv_async_init(loop, &p->async, on_async);
    p->async.data = p;
    p->reader = CreateThread(NULL, 0, reader_main, p, 0, NULL);
    p->writer = CreateThread(NULL, 0, writer_main, p, 0, NULL);
    RegisterWaitForSingleObject(&p->wait, pi.hProcess, on_process_exit, p, INFINITE, WT_EXECUTEONLYONCE);
    return p;
}

bool yc_pty_write(yc_pty *p, const char *data, size_t len) {
    if (!p || p->closing || !len) return true;
    chunk *c = malloc(sizeof *c + len);
    if (!c) abort();
    c->next = NULL;
    c->len = len;
    memcpy(c->data, data, len);
    bool fits;
    uv_mutex_lock(&p->lock);
    fits = p->in_bytes + len <= YC_PTY_INPUT_MAX;   /* too much waiting: this one dropped */
    if (fits) {
        if (p->in_tail) p->in_tail->next = c; else p->in_head = c;
        p->in_tail = c;
        p->in_bytes += len;
        uv_cond_signal(&p->input);
    }
    uv_mutex_unlock(&p->lock);
    if (!fits) free(c);
    return fits;
}

void yc_pty_resize(yc_pty *p, int cols, int rows) {
    if (!p || p->closing || cols <= 0 || rows <= 0) return;
    COORD size = { (SHORT)cols, (SHORT)rows };
    p_resize(p->pc, size);
}

void yc_pty_close(yc_pty *p) {
    if (!p || p->closing) return;
    p->h.on_data = NULL;
    p->h.on_exit = NULL;
    p->closing = true;
    uv_mutex_lock(&p->lock);
    unpause(p);   /* ClosePseudoConsole waits for the output to be read */
    uv_mutex_unlock(&p->lock);
    if (p->job) TerminateJobObject(p->job, 1);
    HANDLE t = CreateThread(NULL, 0, closer_main, p->pc, 0, NULL);
    if (t) CloseHandle(t);
}

void yc_pty_pause(yc_pty *p, bool paused) {
    if (!p || p->closing) return;
    uv_mutex_lock(&p->lock);
    if (!paused) unpause(p);
    else if (!p->exited) p->paused = true;
    uv_mutex_unlock(&p->lock);
}
#endif

/* ConPTY cannot tell what runs in front of the shell: only a run configuration's command counts */
bool yc_pty_foreground_busy(yc_pty *p) { return p && p->command && !p->exited && !p->closing; }
