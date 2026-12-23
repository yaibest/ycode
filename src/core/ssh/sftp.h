/* SFTP version 3 (draft-ietf-secsh-filexfer-02; what OpenSSH's sftp-server speaks), the client's side of the wire: requests
 * put together, answers taken apart. Pure: no connection, no state but the bytes not yet a whole packet. fuzz_sftp. */
#ifndef YC_SFTP_H
#define YC_SFTP_H

#include "base/util.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YC_SFTP_PACKET (256u << 10)   /* one packet's most (OpenSSH's own); an answer said to be longer: the stream is not SFTP, over */
#define YC_SFTP_BLOCK (32u << 10)     /* of a file in one request: every server takes it */

enum { YC_SFTP_INIT = 1, YC_SFTP_VERSION, YC_SFTP_OPEN, YC_SFTP_CLOSE, YC_SFTP_READ, YC_SFTP_WRITE, YC_SFTP_LSTAT, YC_SFTP_FSTAT, YC_SFTP_SETSTAT, YC_SFTP_FSETSTAT,
       YC_SFTP_OPENDIR, YC_SFTP_READDIR, YC_SFTP_REMOVE, YC_SFTP_MKDIR, YC_SFTP_RMDIR, YC_SFTP_REALPATH, YC_SFTP_STAT, YC_SFTP_RENAME, YC_SFTP_READLINK,
       YC_SFTP_STATUS = 101, YC_SFTP_HANDLE, YC_SFTP_DATA, YC_SFTP_NAME, YC_SFTP_ATTRS, YC_SFTP_EXTENDED = 200 };
enum { YC_SFTP_OK = 0, YC_SFTP_EOF, YC_SFTP_NO_FILE, YC_SFTP_DENIED, YC_SFTP_FAILURE, YC_SFTP_BAD_MESSAGE, YC_SFTP_NO_CONNECTION, YC_SFTP_LOST, YC_SFTP_UNSUPPORTED };
enum { YC_SFTP_F_READ = 1, YC_SFTP_F_WRITE = 2, YC_SFTP_F_CREATE = 8, YC_SFTP_F_TRUNC = 16, YC_SFTP_F_EXCL = 32 };

typedef struct { const char *p; size_t n; } yc_sftp_str;   /* into the packet: no NUL after it */

/* what a server tells about a file; what it leaves out: has_* false */
typedef struct { bool has_size, has_mode, has_time; uint64_t size; uint32_t mode, mtime; } yc_sftp_attrs;
bool yc_sftp_is_dir(const yc_sftp_attrs *a);
bool yc_sftp_is_link(const yc_sftp_attrs *a);
bool yc_sftp_is_file(const yc_sftp_attrs *a);   /* (a server that gives no mode: taken as one) */

/* ---- requests, appended to b, each a whole packet ---- */
void yc_sftp_put_init(yb_buf *b);
void yc_sftp_put_path(yb_buf *b, int type, uint32_t id, const char *path);        /* OPENDIR, REMOVE, RMDIR, REALPATH, STAT, LSTAT, READLINK */
void yc_sftp_put_mkdir(yb_buf *b, uint32_t id, const char *path);
void yc_sftp_put_open(yb_buf *b, uint32_t id, const char *path, uint32_t flags, int mode);   /* mode < 0: the server's own */
void yc_sftp_put_handle(yb_buf *b, int type, uint32_t id, yc_sftp_str handle);    /* CLOSE, READDIR, FSTAT */
void yc_sftp_put_read(yb_buf *b, uint32_t id, yc_sftp_str handle, uint64_t at, uint32_t n);
void yc_sftp_put_write(yb_buf *b, uint32_t id, yc_sftp_str handle, uint64_t at, const void *data, uint32_t n);
void yc_sftp_put_chmod(yb_buf *b, uint32_t id, yc_sftp_str handle, int mode);     /* FSETSTAT */
/* over: replacing what is there, in one step (posix-rename@openssh.com: only when the server said it has it); else the
 * plain rename, which fails when the name is taken */
void yc_sftp_put_rename(yb_buf *b, uint32_t id, const char *from, const char *to, bool over);

/* ---- answers ---- */

typedef struct {
    int type;               /* YC_SFTP_STATUS ... */
    uint32_t id;            /* 0: VERSION */
    uint32_t code;          /* STATUS: YC_SFTP_OK ...; VERSION: the version; NAME: how many */
    yc_sftp_str text;       /* STATUS: the server's words; HANDLE, DATA: the bytes; NAME, VERSION: the entries, for the two below */
    yc_sftp_attrs attrs;    /* ATTRS */
} yc_sftp_msg;

bool yc_sftp_read_msg(const char *p, size_t n, yc_sftp_msg *m);   /* one packet without its length; false: not one */
/* NAME's entries one after another: `it` a copy of m->text, moved on; false: no more (or cut short) */
bool yc_sftp_next_name(yc_sftp_str *it, yc_sftp_str *name, yc_sftp_attrs *a);
bool yc_sftp_has_posix_rename(const yc_sftp_msg *version);

/* the stream cut into packets: `got` for each whole one (false: stop). false: not SFTP (`junk` has how it begins) */
typedef struct { char *p; size_t n; bool any; char junk[80]; } yc_sftp_in;
bool yc_sftp_feed(yc_sftp_in *in, const char *b, size_t n, bool (*got)(void *u, const char *p, size_t n), void *u);
void yc_sftp_in_free(yc_sftp_in *in);

#endif
