/* Whether the tests disturb whoever uses this computer (macOS): the windows on the screen that belong to a program of theirs, looked for as long as they run. A program of theirs is one
 * under a folder that is given (the build, the temporary folder), or one that the process which started this one started too, however far down. For each: a window of its on the screen, an icon in the Dock (it is an ordinary app), an
 * item in the menu bar, the keyboard's focus. A line on the first sight of each kind for each process, with the arguments and the YCODE_SELFTEST_* it was started with:
 *
 *   seen <what> <pid> <program> <x,y w x h, layer> | <arguments> | <YCODE_...=...>
 *
 * It looks 20 times a second (one that is there for less is not seen) and starts no window itself. Ended by a signal, or when its parent has gone: then "looked <n> times, <m> seen", exit 0
 * with none and 1 with some. Usage: ycode_winwatch <folder>... (tests/run.sh starts it, and fails with what it saw) */
#import <AppKit/AppKit.h>
#include <libproc.h>
#include <signal.h>
#include <sys/sysctl.h>
#include <unistd.h>

enum { WINDOW = 1, DOCK = 2, MENU_BAR = 4, FOCUS = 8 };
#define PIDS_MAX 4096        /* processes told of; past it the first ones may be told of again */
static struct { pid_t pid; int told; } known[PIDS_MAX];
static int nknown, seen;
static volatile sig_atomic_t over;
static void stop(int s) { (void)s; over = 1; }

static pid_t root;           /* whose descendants are the tests' */
static bool below(pid_t pid) {
    for (int i = 0; i < 32 && pid > 1; i++) {
        struct proc_bsdshortinfo b;
        if (proc_pidinfo(pid, PROC_PIDT_SHORTBSDINFO, 0, &b, sizeof b) != sizeof b) return false;
        if ((pid = (pid_t)b.pbsi_ppid) == root) return true;
    }
    return false;
}

static bool ours(pid_t pid, char *path, int n, char **folders) {
    if (pid == getpid() || proc_pidpath(pid, path, PROC_PIDPATHINFO_MAXSIZE) <= 0) return false;
    for (int i = 0; i < n; i++) if (!strncmp(path, folders[i], strlen(folders[i]))) return true;
    return below(pid);
}

static void started_with(pid_t pid) {   /* its arguments, then what of its environment is the tests' */
    int mib[] = { CTL_KERN, KERN_PROCARGS2, pid };
    static char b[1 << 20];
    size_t n = sizeof b - 1;
    if (sysctl(mib, 3, b, &n, NULL, 0) || n < sizeof(int)) return;
    b[n] = 0;
    int argc = *(int *)(void *)b;
    char *p = b + sizeof(int), *end = b + n;
    p += strlen(p);
    while (p < end && !*p) p++;
    printf(" |");
    for (int i = 0; p < end && *p; i++, p += strlen(p) + 1) {
        if (i == argc) printf(" |");
        const bool scene = !strncmp(p, "YCODE_SELFTEST_", 15) && strncmp(p + 15, "TIMEOUT", 7) && strncmp(p + 15, "REUSE", 5) && strncmp(p + 15, "FILE", 4);
        if (i && (i < argc || scene)) printf(" %.160s", p);
    }
}

static void saw(pid_t pid, int what, const char *path, CGRect r, int layer) {
    int k = 0;
    while (k < nknown && known[k].pid != pid) k++;
    if (k == nknown) { if (nknown == PIDS_MAX) nknown = k = 0; known[nknown++].pid = pid; known[k].told = 0; }
    if (known[k].told & what) return;
    known[k].told |= what;
    seen++;
    printf("seen %s %d %s %.0f,%.0f %.0fx%.0f, layer %d", what == WINDOW ? "window" : what == DOCK ? "dock" : what == MENU_BAR ? "menubar" : "focus", pid, path, r.origin.x, r.origin.y, r.size.width, r.size.height, layer);
    started_with(pid);
    printf("\n");
    fflush(stdout);
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s <folder>...\n", argv[0]); return 2; }
    char *folders[16];
    int nf = 0;
    for (int i = 1; i < argc && nf < 16; i++) {
        char *real = realpath(argv[i], NULL);
        if (real) folders[nf++] = real;
    }
    signal(SIGTERM, stop); signal(SIGINT, stop); signal(SIGHUP, stop);
    const pid_t parent = getppid();
    root = getenv("WINWATCH_ROOT") ? atoi(getenv("WINWATCH_ROOT")) : parent;
    unsigned long looks = 0;
    while (!over && getppid() == parent) {
        @autoreleasepool {
            char path[PROC_PIDPATHINFO_MAXSIZE];
            NSArray *all = CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID));
            for (NSDictionary *w in all) {
                const pid_t pid = [w[(id)kCGWindowOwnerPID] intValue];
                const int layer = [w[(id)kCGWindowLayer] intValue];
                CGRect r = CGRectZero;
                CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)w[(id)kCGWindowBounds], &r);
                if ([w[(id)kCGWindowAlpha] doubleValue] <= 0 || r.size.width < 2 || r.size.height < 2 || !ours(pid, path, nf, folders)) continue;
                saw(pid, layer == CGWindowLevelForKey(kCGStatusWindowLevelKey) ? MENU_BAR : WINDOW, path, r, layer);
            }
            if (looks % 4 == 0) {   /* (the apps: five times a second) */
                [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.001]];   /* (NSWorkspace's list is brought up to date in it) */
                for (NSRunningApplication *a in NSWorkspace.sharedWorkspace.runningApplications)
                    if (a.activationPolicy == NSApplicationActivationPolicyRegular && ours(a.processIdentifier, path, nf, folders)) saw(a.processIdentifier, DOCK, path, CGRectZero, 0);
                NSRunningApplication *front = NSWorkspace.sharedWorkspace.frontmostApplication;
                if (front && ours(front.processIdentifier, path, nf, folders)) saw(front.processIdentifier, FOCUS, path, CGRectZero, 0);
            }
            looks++;
        }
        usleep(45000);
    }
    printf("looked %lu times, %d seen\n", looks, seen);
    return seen != 0;
}
