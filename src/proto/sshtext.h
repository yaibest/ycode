/* What ssh's words say, and the address a person types (docs/design/remote/servers.md SV1, SV5, SV12). Pure: any bytes
 * (tests/fuzz/fuzz_sshconf.c). Both sides use it: the core for the servers it reaches, the window for the address field
 * and its SSH link (ui/link_ssh.c). */
#ifndef YC_SSHTEXT_H
#define YC_SSHTEXT_H

#include <stdbool.h>
#include <stddef.h>

#define YC_SSH_USER 64
#define YC_SSH_HOST 256
#define YC_SSH_PATH 1024

/* "user@host:port", "[::1]:22", "ssh://user@host:port", or a pasted command: "ssh -p 2222 -i ~/.ssh/k -J jump user@host" */
typedef struct {
    char user[YC_SSH_USER], host[YC_SSH_HOST], key[YC_SSH_PATH], jump[YC_SSH_HOST + YC_SSH_USER + 8];
    int port;              /* 0 not said */
    char unknown[200];     /* the words not taken (options with no place here, a command after the host), "" none */
} yc_ssh_addr;
bool yc_ssh_addr_read(const char *in, yc_ssh_addr *out);   /* false: no host in it that ssh would take */
bool yc_ssh_host_ok(const char *s);   /* letters, digits and . _ - : % (not a leading -), at most YC_SSH_HOST - 1 */
bool yc_ssh_user_ok(const char *s);   /* no space, quote, control or shell character, no leading - */

/* a request to do something on a server (proto/msg.h YC_SRV_ASK_KEY) in plain words, for where no card is drawn (a tip, a
 * notification, a phone, a channel): "web-1 (deploy@10.0.3.12)", the folder, the command whole, the agent's reason. malloc'd;
 * NULL: not one */
char *yc_srvask_text(const char *json);
bool yc_srvask_is(const char *json);

/* a command's output for the model, in place: terminal sequences (colors, cursor, titles) taken out, "\r\n" one line's end, a
 * lone "\r" too (a progress line written over), the other control characters gone */
void yc_ssh_plain(char *t);

/* a question ssh asks through SSH_ASKPASS */
enum { YC_SSH_ASK_NONE = 0, YC_SSH_ASK_PASSWORD, YC_SSH_ASK_PASSPHRASE, YC_SSH_ASK_HOSTKEY, YC_SSH_ASK_OTHER, YC_SSH_ASK_SUDO };   /* OTHER: a one-time code, whatever the server words */
typedef struct {
    int kind;
    char user[YC_SSH_USER], host[YC_SSH_HOST];   /* PASSWORD: whose; HOSTKEY: which host (as ssh writes it: [127.0.0.1]:2222) */
    char path[YC_SSH_PATH];                      /* PASSPHRASE: the key's file */
    char type[32], print[128];                   /* HOSTKEY: "ED25519", "SHA256:..." */
} yc_ssh_ask;
void yc_ssh_ask_read(const char *q, size_t n, yc_ssh_ask *out);

/* why a connection ended, from what ssh wrote to its standard error */
enum {
    YC_SSH_OK = 0,          /* the command ran: its own exit status */
    YC_SSH_DENIED,          /* Permission denied */
    YC_SSH_HOSTKEY,         /* the host key not confirmed */
    YC_SSH_HOSTKEY_CHANGED,
    YC_SSH_NO_HOST,         /* the name not resolved */
    YC_SSH_NO_ANSWER,       /* refused, timed out, no route */
    YC_SSH_LOST,            /* connected, then gone */
    YC_SSH_NO_PROGRAM,      /* no ssh on this machine, or it did not start */
    YC_SSH_CONFIG,          /* its own configuration not read (a bad option, a key file that is not there) */
    YC_SSH_CANCELLED,
    YC_SSH_DEADLINE,
    YC_SSH_FAILED,          /* anything else: its last line says */
    YC_SSH_WHYS
};
/* err: its standard error (the end of it). line (cap bytes): the line that says it. print (128 or more, may be NULL):
 * HOSTKEY_CHANGED's new fingerprint, "" when not there */
int yc_ssh_why(const char *err, size_t n, char *line, size_t cap, char *print, size_t print_cap);

#endif
