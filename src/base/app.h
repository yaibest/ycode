/* Which program this is: the names ybase puts in paths, environment variables, sockets and messages. Every program
 * that links ybase defines YC_APP once (ycode: proto/app.c); there is no default, so one that forgets does not link
 * rather than quietly using another program's data folder. */
#ifndef YC_APP_H
#define YC_APP_H

typedef struct {
    const char *id;        /* "ycode": files, sockets, pipes, the tray's autostart entry, messages on stderr */
    const char *name;      /* "YCode": what people see (macOS: <name>.app) */
    const char *env;       /* "YCODE_": the prefix of its environment variables (YCODE_DATA_DIR ...) */
    const char *home;      /* ".ycode": its data folder in the home folder (yc_data_dir) */
    const char *bundle;    /* "dev.ycode": the reverse-DNS prefix (macOS LaunchAgents) */
} yc_app_info;

extern const yc_app_info YC_APP;

/* getenv of the program's variable: yc_app_env("DATA_DIR") is YCODE_DATA_DIR's value for ycode (NULL unset; the name
 * cut at 64 bytes). Thread-safe as getenv is. */
const char *yc_app_env(const char *name);

#endif
