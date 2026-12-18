/* The volumes on macOS and Linux (os/volumes.h): the root, then the mounted ones a person would browse. */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "os/volumes.h"
#include "base/util.h"
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#if defined(__APPLE__)
#include <sys/mount.h>
#include <sys/param.h>
#elif defined(__linux__)
#include <mntent.h>
#endif

/* path is root or below it, on a separator */
static bool below(const char *path, const char *root) {
    size_t n = strlen(root);
    return !strncmp(path, root, n) && (path[n] == 0 || path[n] == '/');
}

static int add(yc_volume *out, int k, int cap, const char *path, const char *name, int kind) {
    if (k >= cap || !path || !*path || strlen(path) >= sizeof out[k].path) return k;
    for (int i = 0; i < k; i++) if (!strcmp(out[i].path, path)) return k;
    yc_snprintf(out[k].path, sizeof out[k].path, "%s", path);
    yc_snprintf(out[k].name, sizeof out[k].name, "%s", name ? name : "");
    out[k].kind = kind;
    return k + 1;
}

#if defined(__linux__)
/* kernel, runtime and container mounts left out; disks, /media, /mnt and network shares kept */
static bool user_mount(const struct mntent *m) {
    const char *p = m->mnt_dir, *type = m->mnt_type;
    static const char *const sys[] = { "/dev", "/proc", "/sys", "/boot", "/etc", "/usr", "/var/lib", "/var/run", "/snap", "/mnt/wsl", "/mnt/wslg" };
    static const char *const pseudo[] = { "proc", "sysfs", "devtmpfs", "devpts", "cgroup", "cgroup2", "securityfs", "pstore", "debugfs", "tracefs",
                                          "configfs", "mqueue", "hugetlbfs", "rpc_pipefs", "binfmt_misc", "fusectl", "nsfs", "efivarfs", "bpf",
                                          "autofs", "overlay", "squashfs", "fuse.portal", "fuse.gvfsd-fuse" };
    if (p[0] != '/' || !strcmp(p, "/")) return false;
    for (size_t i = 0; i < sizeof sys / sizeof sys[0]; i++) if (below(p, sys[i])) return false;
    if (below(p, "/run") && !below(p, "/run/media")) return false;
    for (size_t i = 0; i < sizeof pseudo / sizeof pseudo[0]; i++) if (!strcmp(type, pseudo[i])) return false;
    if (below(p, "/media") || below(p, "/run/media") || below(p, "/mnt")) return true;
    return !strncmp(m->mnt_fsname, "/dev/", 5) || !strcmp(type, "nfs") || !strcmp(type, "nfs4") || !strcmp(type, "cifs") ||
           !strcmp(type, "smb3") || !strncmp(type, "fuse.", 5);
}
static bool network_type(const char *t) { return !strcmp(t, "nfs") || !strcmp(t, "nfs4") || !strcmp(t, "cifs") || !strcmp(t, "smb3") || !strcmp(t, "fuse.sshfs"); }
#endif

int yc_volumes(yc_volume *out, int cap) {
    int k = add(out, 0, cap, "/", "", YC_VOL_ROOT);
#if defined(__APPLE__)
    struct statfs *m;
    int count = getmntinfo(&m, MNT_NOWAIT);
    for (int i = 0; i < count; i++) {
        const char *p = m[i].f_mntonname;
        if ((m[i].f_flags & MNT_DONTBROWSE) || !strcmp(p, "/") || below(p, "/System") || below(p, "/dev")) continue;
        const char *slash = strrchr(p, '/');
        bool net = !(m[i].f_flags & MNT_LOCAL);
        k = add(out, k, cap, p, slash && slash[1] ? slash + 1 : p, net ? YC_VOL_NETWORK : (m[i].f_flags & MNT_REMOVABLE) ? YC_VOL_REMOVABLE : YC_VOL_DISK);
    }
#elif defined(__linux__)
    FILE *f = setmntent("/proc/self/mounts", "r");
    if (f) {
        struct mntent *m;
        while ((m = getmntent(f)) != NULL) {
            if (!user_mount(m)) continue;
            const char *slash = strrchr(m->mnt_dir, '/');
            k = add(out, k, cap, m->mnt_dir, slash && slash[1] ? slash + 1 : m->mnt_dir,
                    network_type(m->mnt_type) ? YC_VOL_NETWORK : below(m->mnt_dir, "/media") || below(m->mnt_dir, "/run/media") ? YC_VOL_REMOVABLE : YC_VOL_DISK);
        }
        endmntent(f);
    }
#endif
    return k;
}
