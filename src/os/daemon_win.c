/* os/daemon.h on Windows: the core started detached and out of our job (libuv's job allows breakaway; the
 * agents keep their own kill-on-close jobs, made inside the core), a named pipe per data folder, LockFileEx.
 * Run on 102windev (docs/testing.md, Windows). */
#ifdef _WIN32
#include <uv.h>   /* before windows.h (winsock2) */
#include "os/daemon.h"
#include "base/app.h"
#include "os/win32.h"
#include "base/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char *yc_self_exe(void) {
    wchar_t buf[32768];
    DWORD n = GetModuleFileNameW(NULL, buf, 32768);
    if (!n || n >= 32768) return NULL;
    return yc_utf8(buf);
}

/* this process's own environment with YCODE_DATA_DIR set (not os/env.c's: a window never captures one, so that would
 * be empty and the core would start with no Path, ComSpec or SystemRoot) */
static wchar_t *own_env_with(const char *dd) {
    wchar_t *cur = GetEnvironmentStringsW(), *wdd = yc_wide(dd);
    char k8[80];
    yc_snprintf(k8, sizeof k8, "%sDATA_DIR=", YC_APP.env);
    wchar_t *key = yc_wide(k8);
    size_t n = 0;
    for (const wchar_t *p = cur; p && *p; p += wcslen(p) + 1) n += wcslen(p) + 1;
    size_t ndd = wcslen(wdd) + 1;
    wchar_t *out = malloc(sizeof(wchar_t) * (n + ndd + 1));
    if (!out) abort();
    size_t k = 0;
    for (const wchar_t *p = cur; p && *p; p += wcslen(p) + 1) {
        size_t l = wcslen(p) + 1;
        if (key && !_wcsnicmp(p, key, wcslen(key))) continue;   /* (replaced below) */
        memcpy(out + k, p, sizeof(wchar_t) * l);
        k += l;
    }
    memcpy(out + k, wdd, sizeof(wchar_t) * ndd);
    k += ndd;
    out[k] = 0;
    if (cur) FreeEnvironmentStringsW(cur);
    free(wdd);
    free(key);
    return out;
}

bool yc_spawn_detached(const char *exe, const char *arg, const char *data_dir, const char *log, char **err) {
    char *argv[] = { (char *)exe, (char *)arg, NULL };
    wchar_t *cmd = yc_command_line(argv), *wexe = yc_wide(exe);
    char *dd = yc_printf("%sDATA_DIR=%s", YC_APP.env, data_dir);
    wchar_t *envb = own_env_with(dd);
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    wchar_t *wlog = yc_wide(log ? log : "NUL");
    HANDLE out = CreateFileW(wlog, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    HANDLE in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
    /* only these two handles go to the core (PROC_THREAD_ATTRIBUTE_HANDLE_LIST): inheriting all of them would hand it
     * the window's own inheritable ones, its stdout pipe among them, and a resident core (a bot's schedule) would then
     * hold that pipe open for good: whoever reads the window's output (a test's $(...)) never sees its end */
    HANDLE list[2];
    DWORD nl = 0;
    if (in != INVALID_HANDLE_VALUE) list[nl++] = in;
    if (out != INVALID_HANDLE_VALUE) list[nl++] = out;
    STARTUPINFOEXW si;
    memset(&si, 0, sizeof si);
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = in;
    si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = out;
    SIZE_T asz = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &asz);
    char *abuf = asz ? malloc(asz) : NULL;
    if (asz && !abuf) abort();
    BOOL inherit = FALSE;   /* nothing to inherit when neither opened */
    if (abuf && nl && InitializeProcThreadAttributeList((LPPROC_THREAD_ATTRIBUTE_LIST)abuf, 1, 0, &asz)) {
        si.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)abuf;
        if (UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, list, nl * sizeof(HANDLE), NULL, NULL))
            inherit = TRUE;
    }
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof pi);
    DWORD flags = DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP | CREATE_BREAKAWAY_FROM_JOB | CREATE_UNICODE_ENVIRONMENT
                | (si.lpAttributeList ? EXTENDED_STARTUPINFO_PRESENT : 0);
    BOOL ok = CreateProcessW(wexe, cmd, NULL, NULL, inherit, flags, envb, NULL, &si.StartupInfo, &pi);
    if (!ok && GetLastError() == ERROR_ACCESS_DENIED)   /* a job that allows no breakaway: started inside it then */
        ok = CreateProcessW(wexe, cmd, NULL, NULL, inherit, flags & ~(DWORD)CREATE_BREAKAWAY_FROM_JOB, envb, NULL, &si.StartupInfo, &pi);
    if (si.lpAttributeList) DeleteProcThreadAttributeList(si.lpAttributeList);
    free(abuf);
    if (!ok && err) *err = yc_printf("CreateProcess failed (%lu)", (unsigned long)GetLastError());
    if (ok) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    if (in != INVALID_HANDLE_VALUE) CloseHandle(in);
    free(cmd); free(wexe); free(dd); free(envb); free(wlog);
    return ok != 0;
}

char *yc_core_endpoint(const char *data_dir) {
    uint64_t h = 1469598103934665603ull;
    for (const char *s = data_dir; *s; s++) h = (h ^ (unsigned char)*s) * 1099511628211ull;
    return yc_printf("\\\\.\\pipe\\%s-%016llx", YC_APP.id, (unsigned long long)h);
}

bool yc_lock_take(const char *path) {
    wchar_t *w = yc_wide(path);
    HANDLE f = CreateFileW(w, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    free(w);
    if (f == INVALID_HANDLE_VALUE) return false;
    OVERLAPPED o;
    memset(&o, 0, sizeof o);
    if (!LockFileEx(f, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &o)) { CloseHandle(f); return false; }
    return true;   /* the handle stays open: the lock lasts until the process ends */
}

bool yc_pid_alive(int64_t pid) {
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    if (!p) return false;
    DWORD code = 0;
    BOOL ok = GetExitCodeProcess(p, &code);
    CloseHandle(p);
    return ok && code == STILL_ACTIVE;
}

int64_t yc_self_pid(void) { return (int64_t)GetCurrentProcessId(); }
char *yc_core_token(const char *data_dir) {
    char *path = yc_printf("%s/run/core.token", data_dir);
    FILE *f = fopen(path, "rb");
    free(path);
    if (!f) return NULL;
    char buf[80] = "";
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = 0;
    return n ? yc_strdup(buf) : NULL;
}
int64_t yc_core_pid(const char *data_dir) {
    char *path = yc_printf("%s/run/core.pid", data_dir);
    FILE *f = fopen(path, "rb");
    free(path);
    if (!f) return 0;
    long long pid = 0;
    if (fscanf(f, "%lld", &pid) != 1) pid = 0;
    fclose(f);
    return (int64_t)pid;
}

bool yc_pid_runs_self(int64_t pid) {
    if (pid <= 0) return false;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    if (!p) return false;
    wchar_t buf[32768], own[32768];
    DWORD n = 32768;
    BOOL ok = QueryFullProcessImageNameW(p, 0, buf, &n);
    CloseHandle(p);
    DWORD m = GetModuleFileNameW(NULL, own, 32768);
    return ok && m && m < 32768 && _wcsicmp(buf, own) == 0;
}

bool yc_pid_kill(int64_t pid) {
    HANDLE p = OpenProcess(PROCESS_TERMINATE, FALSE, (DWORD)pid);
    if (!p) return false;
    BOOL ok = TerminateProcess(p, 9);
    CloseHandle(p);
    return ok != 0;
}
const char *yc_build_id(void) {
    static char id[64];
    if (id[0]) return id;
    if (yc_app_env("BUILD_ID")) { yc_snprintf(id, sizeof id, "%s", yc_app_env("BUILD_ID")); return id; }   /* a test: another build */
    char *exe = yc_self_exe();
    uv_fs_t st;
    if (exe && uv_fs_stat(NULL, &st, exe, NULL) == 0) yc_snprintf(id, sizeof id, "%llu-%lld", (unsigned long long)st.statbuf.st_size, (long long)st.statbuf.st_mtim.tv_sec);
    else yc_snprintf(id, sizeof id, "?");
    if (exe) uv_fs_req_cleanup(&st);
    free(exe);
    return id;
}
char *yc_build_id_now(void) {
    char *exe = yc_self_exe(), *id;
    uv_fs_t st;
    if (exe && uv_fs_stat(NULL, &st, exe, NULL) == 0) id = yc_printf("%llu-%lld", (unsigned long long)st.statbuf.st_size, (long long)st.statbuf.st_mtim.tv_sec);
    else id = yc_strdup("?");
    if (exe) uv_fs_req_cleanup(&st);
    free(exe);
    return id;
}
#endif

bool yc_spawn_core(const char *exe, const char *data_dir, const char *log, char **err) { return yc_spawn_detached(exe, "--core", data_dir, log, err); }
