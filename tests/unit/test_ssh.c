/* Servers over SSH (docs/design/remote/servers.md): the address field, ssh's questions and failures, the person's
 * configuration, a command as it is sent. */
#include "unit.h"
#include "base/util.h"
#include "core/ssh/sshconf.h"
#include "core/ssh/sshwrap.h"
#include "proto/sshtext.h"
#include <string.h>

static void address(void) {
    yc_ssh_addr a;
    CHECK(yc_ssh_addr_read("deploy@10.0.3.12:2222", &a) && !strcmp(a.user, "deploy") && !strcmp(a.host, "10.0.3.12") && a.port == 2222 && !a.unknown[0]);
    CHECK(yc_ssh_addr_read("  web-1.example.com ", &a) && !a.user[0] && !strcmp(a.host, "web-1.example.com") && a.port == 0);
    CHECK(yc_ssh_addr_read("root@[::1]:22", &a) && !strcmp(a.host, "::1") && a.port == 22);
    CHECK(yc_ssh_addr_read("fe80::1%en0", &a) && !strcmp(a.host, "fe80::1%en0") && a.port == 0);
    CHECK(yc_ssh_addr_read("ssh://ops@h:2200/", &a) && !strcmp(a.host, "h") && a.port == 2200);
    CHECK(yc_ssh_addr_read("a@corp.com@h", &a) && !strcmp(a.user, "a@corp.com") && !strcmp(a.host, "h"));
    CHECK(yc_ssh_addr_read("ssh -p 2222 -i '~/.ssh/my key' -J jump@bastion:22 ops@h", &a) && a.port == 2222 && !strcmp(a.key, "~/.ssh/my key")
          && !strcmp(a.jump, "jump@bastion:22") && !strcmp(a.user, "ops") && !a.unknown[0]);
    CHECK(yc_ssh_addr_read("ssh -p2222 -l ops -o IdentityFile=~/k -oStrictHostKeyChecking=no -v h uname -a", &a) && a.port == 2222 && !strcmp(a.user, "ops")
          && !strcmp(a.key, "~/k") && !strcmp(a.unknown, "-o StrictHostKeyChecking=no -v uname -a"));
    static const char *const BAD[] = { "", "   ", "-oProxyCommand=x", "h:0", "h:99999", "h:22x", "a b", "u@", "@h", "h;rm", "$(x)@h", "ssh", "ssh -p", "ssh -p x h", "[::1", "`id`" };
    for (size_t i = 0; i < sizeof BAD / sizeof *BAD; i++) { if (yc_ssh_addr_read(BAD[i], &a)) printf("  taken: \"%s\"\n", BAD[i]); CHECK(!yc_ssh_addr_read(BAD[i], &a)); }
}

static void asks(void) {
    yc_ssh_ask a;
#define ASK(s) yc_ssh_ask_read(s, strlen(s), &a)
    ASK("dev@127.0.0.1's password: ");
    CHECK(a.kind == YC_SSH_ASK_PASSWORD && !strcmp(a.user, "dev") && !strcmp(a.host, "127.0.0.1"));
    ASK("(dev@127.0.0.1) Password: ");
    CHECK(a.kind == YC_SSH_ASK_PASSWORD && !strcmp(a.user, "dev") && !strcmp(a.host, "127.0.0.1"));
    ASK("(dev@127.0.0.1) Verification code: ");
    CHECK(a.kind == YC_SSH_ASK_OTHER);
    ASK("(evil@x) \nroot@bank's password: ");   /* a server's words with a password question's end: not one */
    CHECK(a.kind == YC_SSH_ASK_OTHER);
    ASK("Enter passphrase for key '/Users/x y/.ssh/id_ed25519': ");
    CHECK(a.kind == YC_SSH_ASK_PASSPHRASE && !strcmp(a.path, "/Users/x y/.ssh/id_ed25519"));
    ASK("The authenticity of host '[127.0.0.1]:22022 ([127.0.0.1]:22022)' can't be established.\nED25519 key fingerprint is SHA256:j8XUaPYiquVkEFFhmxDDMdtU0Wr+pEsxls8AwG1Z4BM.\n"
        "This key is not known by any other names.\nAre you sure you want to continue connecting (yes/no/[fingerprint])? ");
    CHECK(a.kind == YC_SSH_ASK_HOSTKEY && !strcmp(a.host, "[127.0.0.1]:22022") && !strcmp(a.type, "ED25519") && !strcmp(a.print, "SHA256:j8XUaPYiquVkEFFhmxDDMdtU0Wr+pEsxls8AwG1Z4BM"));
    yc_ssh_ask_read(NULL, 0, &a);
    CHECK(a.kind == YC_SSH_ASK_NONE);
#undef ASK
}

static void whys(void) {
    char line[200], print[128];
#define WHY(s) yc_ssh_why(s, strlen(s), line, sizeof line, print, sizeof print)
    CHECK(WHY("dev@h: Permission denied (publickey,password).\n") == YC_SSH_DENIED && !strcmp(line, "dev@h: Permission denied (publickey,password)."));
    CHECK(WHY("ssh: Could not resolve hostname nope: nodename nor servname provided, or not known\r\n") == YC_SSH_NO_HOST);
    CHECK(WHY("ssh: connect to host 10.0.0.9 port 22: Operation timed out\n") == YC_SSH_NO_ANSWER);
    CHECK(WHY("@@@\n@    WARNING: REMOTE HOST IDENTIFICATION HAS CHANGED!     @\n@@@\nThe fingerprint for the ED25519 key sent by the remote host is\nSHA256:abc+/9.\n"
              "Offending ED25519 key in /x/known_hosts:3\nHost key verification failed.\n") == YC_SSH_HOSTKEY_CHANGED && !strcmp(print, "SHA256:abc+/9"));
    CHECK(WHY("Host key verification failed.\n") == YC_SSH_HOSTKEY && !print[0]);
    CHECK(WHY("banner\n\nsomething odd\n\n") == YC_SSH_FAILED && !strcmp(line, "something odd"));
    CHECK(WHY("") == YC_SSH_FAILED && !line[0]);
#undef WHY
}

static void inc(void *u, const char *p) { yb_buf *b = u; yb_buf_puts(b, p); yb_buf_puts(b, "|"); }
static void config(void) {
    static const char T[] = "# mine\nHost web-1 web-2 *.internal !web-3\n  HostName 10.0.0.1\nhost=db \"quoted name\" -bad # not this\n\tHost\tapi web-1\r\n"
                            "Include conf.d/* \"~/more config\"\nMatch host x exec \"test -f /x\"\nHostName nope\nHosts no\nHost last";
    yc_sshconf c = { 0 };
    yb_buf b = { 0 };
    yc_sshconf_scan(&c, T, sizeof T - 1, inc, &b);
    char *in = yb_buf_take(&b);
    CHECK(c.n == 5 && !strcmp(c.names[0], "web-1") && !strcmp(c.names[1], "web-2") && !strcmp(c.names[2], "db") && !strcmp(c.names[3], "api") && !strcmp(c.names[4], "last"));
    CHECK(c.match_exec && !strcmp(in, "conf.d/*|~/more config|"));
    free(in);
    yc_sshconf_free(&c);
    yc_ssh_g g;
    static const char G[] = "host web-1\nuser deploy\nhostname 10.0.3.12\nport 2222\nidentityfile ~/.ssh/a\nidentityfile ~/.ssh/b\nproxyjump none\nproxycommand nc %h %p\nuserknownhostsfile /a/known_hosts /b/known_hosts2\r\n";
    CHECK(yc_ssh_g_read(G, sizeof G - 1, &g) && !strcmp(g.user, "deploy") && !strcmp(g.host, "10.0.3.12") && g.port == 2222 && g.keys == 2 && !strcmp(g.key, "~/.ssh/a")
          && !g.jump[0] && !strcmp(g.proxy, "nc %h %p") && !strcmp(g.known, "/a/known_hosts"));
    CHECK(!yc_ssh_g_read("user x\n", 7, &g));
}

static void wrap(void) {
    const char *why;
    char *w = yc_ssh_wrap("echo 'a' \"$b\" !\n\xe4\xb8\xad", 19, "m1", NULL, &why);
    CHECK(w && !why && !strncmp(w, "exec /bin/sh -c 'eval \"$(printf %b \"", 35) && strstr(w, "echo \\0047a\\0047 \\0042\\0044b\\0042 \\0041\\0012\\0344\\0270\\0255\")\"'"));
    for (char *p = w + 36; p && p < w + strlen(w) - 4; p++) if (*p == '\'' || *p == '"' || *p == '!' || *p == '$' || *p == '\n' || (*p == '\\' && p[1] != '0')) { CHECK(!"a character a shell reads"); break; }
    free(w);
    char *big = malloc(YC_SSH_CMD_MAX + 1);
    memset(big, '"', YC_SSH_CMD_MAX + 1);
    CHECK(!yc_ssh_wrap(big, YC_SSH_CMD_MAX + 1, "m", NULL, &why) && why);
    CHECK(!yc_ssh_wrap(big, YC_SSH_CMD_MAX, "m", NULL, &why) && why);   /* (it fits, what it becomes does not) */
    free(big);
    CHECK(!yc_ssh_wrap("a\0b", 3, "m", NULL, &why) && why);
    long g = 0;
    size_t from = 0, to = 0;
    static const char E[] = "motd\nm1x 5\nm1 4242\nrest";
    CHECK(yc_ssh_mark_read(E, sizeof E - 1, "m1", &g, &from, &to) && g == 4242 && from == 11 && !strcmp(E + to, "rest"));
    CHECK(!yc_ssh_mark_read("m1 42", 5, "m1", &g, &from, &to) && !yc_ssh_mark_read("", 0, "m1", &g, &from, &to));
    char *q = yc_ssh_quote("it's");
    CHECK(!strcmp(q, "'it'\\''s'"));
    free(q);
}

void test_ssh(void) { address(); asks(); whys(); config(); wrap(); }
