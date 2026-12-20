/* Running a short command and collecting its output, Windows: CreateProcessW
 * with a pipe, in a job so nothing it starts outlives it. The pipe is polled
 * (PeekNamedPipe) so the deadline and the cancel flag (proc.h) are checked every
 * 50 ms; a command stopped takes its whole job with it. */
#ifdef _WIN32
#include "os/proc.h"
#include "base/app.h"
#include "os/env.h"
#include "base/util.h"
#include "os/win32.h"
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int run(const char *cwd, char **argv, char **extra_env, char **out, size_t *out_len, size_t max_out, bool merge_err, const char *in_path,
               bool *cut) {   /* cut: over max_out, the first max_out bytes kept and *cut set (else none) */
    if (out) *out = NULL;
    if (out_len) *out_len = 0;
    yc_run_limits lim = yc_run_limits_now();
    if (yc_cancel_is_set(lim.cancel)) return YC_RUN_CANCELLED;
    char *exe = yc_env_which(argv[0]);
    if (!exe) return YC_RUN_FAILED;
    char **sh_argv = NULL, **argv_in = argv, *sh_script = NULL;   /* a test's stand-in script (YCODE_TEST_BIN: tests/fake_git.sh as "git"): through Git for Windows' sh */
    const char *tb = yc_app_env("TEST_BIN");
    if (tb && *tb && !strncmp(exe, tb, strlen(tb))) {
        FILE *f = fopen(exe, "rb");
        char head[2] = { 0 };
        bool script = f && fread(head, 1, 2, f) == 2 && head[0] == '#' && head[1] == '!';
        if (f) fclose(f);
        char *sh = script ? yc_env_which("sh") : NULL;
        if (sh) {
            int n = 0;
            while (argv[n]) n++;
            sh_argv = calloc((size_t)n + 2, sizeof(char *));
            if (!sh_argv) abort();
            sh_argv[0] = argv[0];   /* (its name: replaced by exe below, as for any command) */
            sh_argv[1] = sh_script = exe;
            for (int i = 1; i <= n; i++) sh_argv[i + 1] = argv[i];
            argv = sh_argv;
            exe = sh;
        }
    }
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE rd = NULL, wr = NULL, nul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
    HANDLE in = nul;
    if (in_path) {   /* stdin from a file */
        wchar_t *wp = yc_wide(in_path);
        in = CreateFileW(wp, GENERIC_READ, FILE_SHARE_READ, &sa, OPEN_EXISTING, 0, NULL);
        free(wp);
        if (in == INVALID_HANDLE_VALUE) { CloseHandle(nul); free(exe); free(sh_script); free(sh_argv); return YC_RUN_FAILED; }
    }
    if (!CreatePipe(&rd, &wr, &sa, 0)) { if (in != nul) CloseHandle(in); free(exe); free(sh_script); free(sh_argv); return YC_RUN_FAILED; }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    /* only these three handles reach the child */
    HANDLE inherit[3] = { nul, wr, in };
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &size);
    LPPROC_THREAD_ATTRIBUTE_LIST attrs = malloc(size);
    InitializeProcThreadAttributeList(attrs, 1, 0, &size);
    UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, (in != nul ? 3 : 2) * sizeof(HANDLE), NULL, NULL);
    STARTUPINFOEXW si;
    memset(&si, 0, sizeof si);
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = in;
    si.StartupInfo.hStdOutput = wr;
    si.StartupInfo.hStdError = merge_err ? wr : nul;
    si.lpAttributeList = attrs;
    char *argv0 = argv[0];
    argv[0] = exe;
    wchar_t *cmd = yc_command_line(argv);
    argv[0] = argv0;
    char **extra = yc_run_env_extra(argv, extra_env);
    wchar_t *wexe = yc_wide(exe), *wcwd = yc_wide(cwd), *env = yc_env_block_drop(yc_run_env_drop(argv), extra);
    free(extra);
    PROCESS_INFORMATION pi;
    HANDLE job = yc_kill_job();
    BOOL ok = CreateProcessW(wexe, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT,
                             env, wcwd, &si.StartupInfo, &pi);
    CloseHandle(wr);
    CloseHandle(nul);
    if (in != nul) CloseHandle(in);
    DeleteProcThreadAttributeList(attrs);
    argv = argv_in;   /* (the caller's own again: the stop note below names its command) */
    free(attrs); free(cmd); free(wexe); free(wcwd); free(env); free(exe); free(sh_script); free(sh_argv);
    if (!ok) { CloseHandle(rd); if (job) CloseHandle(job); return YC_RUN_FAILED; }
    if (job) AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    double started = yc_now();
    yc_buf b = { 0 };
    char chunk[16384];
    DWORD n;
    bool over = false;
    int stopped = 0;
    for (;;) {   /* until every writer closed the pipe (ERROR_BROKEN_PIPE), or a stop */
        DWORD avail = 0;
        if (!PeekNamedPipe(rd, NULL, 0, NULL, &avail, NULL)) break;
        if (avail) {
            if (!ReadFile(rd, chunk, avail < sizeof chunk ? avail : (DWORD)sizeof chunk, &n, NULL) || !n) break;
            if (!over) yc_buf_append(&b, chunk, n);
            if (b.len > max_out) over = true;   /* keep draining, so the command is not blocked writing */
            continue;
        }
        if (yc_cancel_is_set(lim.cancel)) { stopped = YC_RUN_CANCELLED; break; }
        if (yc_now() - started >= lim.seconds) { stopped = YC_RUN_TIMEOUT; break; }
        Sleep(50);
    }
    CloseHandle(rd);
    while (!stopped && WaitForSingleObject(pi.hProcess, 50) == WAIT_TIMEOUT) {   /* its output closed; it may still run */
        if (yc_cancel_is_set(lim.cancel)) stopped = YC_RUN_CANCELLED;
        else if (yc_now() - started >= lim.seconds) stopped = YC_RUN_TIMEOUT;
    }
    if (stopped) {
        if (job) TerminateJobObject(job, 1);
        else TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 2000);
    }
    DWORD code = (DWORD)-1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    if (job) CloseHandle(job);
    if (stopped && merge_err && !over) {
        char *note = yc_run_stop_note(argv, stopped, lim.seconds);
        if (note) { yc_buf_puts(&b, note); free(note); }
    }
    if (cut) *cut = over;
    if (over && cut) { b.len = max_out; over = false; }   /* the head, whole lines or not: the caller trims */
    if (out && !over && out_len) *out_len = b.len;
    if (out) *out = over ? (yc_buf_free(&b), NULL) : yc_buf_take(&b);
    else yc_buf_free(&b);
    /* past 255 it did not exit, it ended: a crash's NTSTATUS (0xC0000005...) or MSYS's signal << 8 (a sh killed: 2304);
     * YC_RUN_FAILED, as a signal is on POSIX (proc.h) */
    return stopped ? stopped : code > 255 ? YC_RUN_FAILED : (int)code;
}

int yc_run(const char *cwd, char **argv, char **extra_env, char **out, size_t max_out) {
    return run(cwd, argv, extra_env, out, NULL, max_out, false, NULL, NULL);
}

int yc_run_merged(const char *cwd, char **argv, char **out, size_t max_out) {
    return run(cwd, argv, NULL, out, NULL, max_out, true, NULL, NULL);
}

int yc_run_bytes(const char *cwd, char **argv, char **out, size_t *out_len, size_t max_out) {
    return run(cwd, argv, NULL, out, out_len, max_out, false, NULL, NULL);
}

int yc_run_bytes_head(const char *cwd, char **argv, char **out, size_t *out_len, size_t max_out, bool *cut) {
    return run(cwd, argv, NULL, out, out_len, max_out, false, NULL, cut);
}

int yc_run_stdin(const char *cwd, char **argv, const char *in_path, char **out, size_t max_out) {
    return run(cwd, argv, NULL, out, NULL, max_out, false, in_path, NULL);
}

int yc_run_stdin_bytes(const char *cwd, char **argv, const char *in_path, char **out, size_t *out_len, size_t max_out) {
    return run(cwd, argv, NULL, out, out_len, max_out, false, in_path, NULL);
}
#endif
