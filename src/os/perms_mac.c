/* The system's permissions on macOS (perms.h): TCC, read the only ways it can be without asking.
 *
 * Full Disk Access: the user's TCC database opens only with it (no prompt either way). A folder (Desktop,
 * Documents, Downloads, another volume): its listing read; the first time it may show the prompt, and the
 * read waits for the answer. Whose permissions they are: the responsible process (the private
 * responsibility_get_pid_responsible_for_pid, weakly linked as responsibility_spawnattrs_setdisclaim is in
 * daemon_posix.c). The signature: Security's view of this executable. */
#include "os/perms.h"
#include <Security/Security.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <libproc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

extern pid_t responsibility_get_pid_responsible_for_pid(pid_t pid) __attribute__((weak_import));

int yc_perm_full_disk(void) {
    const char *home = getenv("HOME");
    char p[1024];
    if (!home) return YC_PERM_UNKNOWN;
    snprintf(p, sizeof p, "%s/Library/Application Support/com.apple.TCC/TCC.db", home);
    int fd = open(p, O_RDONLY);
    if (fd >= 0) { close(fd); return YC_PERM_GRANTED; }
    return errno == EPERM || errno == EACCES ? YC_PERM_DENIED : YC_PERM_UNKNOWN;
}

int yc_perm_folders(const char *home, yc_perm_folder *out, int max) {
    int n = 0;
    bool own = !home;
    if (own) home = getenv("HOME");
    static const char *const names[3] = { "Desktop", "Documents", "Downloads" };
    for (int i = 0; home && i < 3 && n < max; i++) {
        out[n].kind = YC_PERM_DESKTOP + i;
        snprintf(out[n].path, sizeof out[n].path, "%s/%s", home, names[i]);
        n++;
    }
    if (!own) return n;   /* a test's home: its folders only */
    /* the other volumes: a mount point under /Volumes that is not the startup disk (its entry is a link to /) */
    DIR *d = opendir("/Volumes");
    struct dirent *e;
    while (d && n < max && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char p[1024];
        snprintf(p, sizeof p, "/Volumes/%s", e->d_name);
        struct stat st;
        struct statfs fs;
        if (lstat(p, &st) || !S_ISDIR(st.st_mode) || statfs(p, &fs) || strcmp(fs.f_mntonname, p) || (fs.f_flags & MNT_ROOTFS)) continue;
        out[n].kind = (fs.f_flags & MNT_LOCAL) ? YC_PERM_REMOVABLE : YC_PERM_NETWORK;
        snprintf(out[n].path, sizeof out[n].path, "%s", p);
        n++;
    }
    if (d) closedir(d);
    return n;
}

int yc_perm_probe(const char *path) {
    DIR *d = opendir(path);
    if (!d) return errno == ENOENT || errno == ENOTDIR ? YC_PERM_ABSENT : errno == EPERM || errno == EACCES ? YC_PERM_DENIED : YC_PERM_UNKNOWN;
    errno = 0;
    struct dirent *e = readdir(d);   /* the listing itself is what is protected */
    int err = errno;
    closedir(d);
    return !e && (err == EPERM || err == EACCES) ? YC_PERM_DENIED : YC_PERM_GRANTED;
}

bool yc_perm_owner(char *name, size_t cap) {
    if (!responsibility_get_pid_responsible_for_pid) return false;
    pid_t self = getpid(), r = responsibility_get_pid_responsible_for_pid(self);
    if (r <= 0 || r == self) return false;
    char path[PROC_PIDPATHINFO_MAXSIZE];
    if (proc_pidpath(r, path, sizeof path) <= 0) return false;
    /* the app it belongs to: ".../iTerm.app/Contents/MacOS/iTerm2" is iTerm */
    char *app = strstr(path, ".app/");
    if (app) {
        *app = 0;
        char *slash = strrchr(path, '/');
        snprintf(name, cap, "%s", slash ? slash + 1 : path);
    } else {
        char *slash = strrchr(path, '/');
        snprintf(name, cap, "%s", slash ? slash + 1 : path);
    }
    return true;
}

static bool cfstr(CFStringRef s, char *out, size_t cap) { return s && CFStringGetCString(s, out, (CFIndex)cap, kCFStringEncodingUTF8); }

int yc_perm_signature(char *who, size_t cap) {
    if (cap) who[0] = 0;
    SecCodeRef self = NULL;
    SecStaticCodeRef st = NULL;
    CFDictionaryRef info = NULL;
    int kind = YC_SIGN_NONE;
    if (SecCodeCopySelf(kSecCSDefaultFlags, &self) == errSecSuccess && SecCodeCopyStaticCode(self, kSecCSDefaultFlags, &st) == errSecSuccess &&
        SecCodeCopySigningInformation(st, kSecCSSigningInformation, &info) == errSecSuccess && info) {
        CFArrayRef certs = CFDictionaryGetValue(info, kSecCodeInfoCertificates);
        if (certs && CFGetTypeID(certs) == CFArrayGetTypeID() && CFArrayGetCount(certs) > 0) {
            CFStringRef s = SecCertificateCopySubjectSummary((SecCertificateRef)CFArrayGetValueAtIndex(certs, 0));
            cfstr(s, who, cap);
            if (s) CFRelease(s);
            kind = !strncmp(who, "Developer ID Application", 24) ? YC_SIGN_DEVID : YC_SIGN_CERT;
        } else if (CFDictionaryGetValue(info, kSecCodeInfoIdentifier)) kind = YC_SIGN_ADHOC;   /* signed, by no one: the linker's or `codesign -s -` */
    }
    if (info) CFRelease(info);
    if (st) CFRelease(st);
    if (self) CFRelease(self);
    return kind;
}
