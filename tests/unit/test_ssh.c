/* Servers over SSH (docs/design/remote/servers.md): the address field, ssh's questions and failures, the person's
 * configuration, a command as it is sent. */
#include "unit.h"
#include "base/util.h"
#include "core/ssh/sshconf.h"
#include "core/ssh/sshwrap.h"
#include "core/ssh/readonly.h"
#include "core/ssh/ownssh.h"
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

static bool own_put(void *u, const char *h) { yb_buf *b = u; yb_buf_puts(b, h); yb_buf_puts(b, "|"); return false; }
static void own(void) {
    static const char *const T[][2] = {
        { "ssh web-1", "web-1|" }, { "ssh -p 22 -i ~/k deploy@web-1 'ssh x; ls'", "web-1|" }, { "cd x && sudo ssh -tt root@10.0.0.1 uptime | grep ssh", "10.0.0.1|" },
        { "scp -r ./a b.txt dev@web:/srv/ other:x", "web|other|" }, { "rsync -avz -e 'ssh -p 2' . db:/x", "db|" }, { "sftp -b f ops@h", "h|" }, { "ssh ssh://u@h:22/", "h|" },
        { "ssh -p2222 [fe80::1]", "fe80::1|" }, { "ssh fe80::1", "fe80::1|" }, { "A=1 /usr/bin/ssh h; ssh k", "h|k|" }, { "echo ssh web-1", "" }, { "git push; ls ssh", "" }, { "ssh", "" }, { "ssh -", "-|" },
        { "scp a b", "" }, { "ssh 'we", "we|" } };
    for (size_t i = 0; i < sizeof T / sizeof *T; i++) {
        yb_buf b = { 0 };
        yc_ownssh_hosts(T[i][0], strlen(T[i][0]), own_put, &b);
        char *g = yb_buf_take(&b);
        if (strcmp(g ? g : "", T[i][1])) { fprintf(stderr, "own ssh: %s: %s\n", T[i][0], g ? g : ""); CHECK(0); }
        free(g);
    }
}

static void plain(void) {
    char t[] = "\x1b[1;32mok\x1b[0m\r\n10%\r20%\r\n\x1b]0;title\x07" "a\x08" "b\x1b(B\x1b" "7\tc\x7f\x1b]8;;x\x1b\\d\x1b[";
    yc_ssh_plain(t);
    CHECK(!strcmp(t, "ok\n10%\n20%\nab\tcd"));
}

static void sudo_wrap(void) {
    char *w = yc_ssh_sudo("echo a", 6, "ASK1", "BEGUN1", "/srv/it's");
    CHECK(w && strstr(w, "sudo") && strstr(w, "ASK1") && strstr(w, "BEGUN1"));
    free(w);
}

static bool ro(const char *c) { return yc_ssh_readonly(c, strlen(c), NULL); }
static void readonly(void) {
    static const char *const YES[] = { "df -h", "uptime", "ls -la /var/log", "tail -n 200 /var/log/nginx/error.log", "tail -f x", "systemctl status nginx", "systemctl --failed", "systemctl",
        "systemctl --no-pager status nginx -l", "journalctl -u nginx -n50 --no-pager --since '1 hour ago'", "journalctl -u nginx _PID=1", "docker ps -a", "docker logs --tail=100 web",
        "docker logs --tail 100 web", "git status", "git -C /srv/app log --oneline -n 5", "grep -rn 'a|b$' /etc/nginx", "ps aux", "free -m", "date", "date +%F", "date -u '+%F %T'",
        "ip a", "ip -br addr show", "ip route get 8.8.8.8", "ip link show dev eth0", "service nginx status", "crontab -l", "rpm -qa", "rpm -q -l bash", "hostname -f", "hostname", "cat ''",
        "ss -tlnp", "kubectl get pods -n web", "dpkg -l", "cat /dev/null", "  df\t-h  ", "top -b -n1", "echo \"it's\"", "head -5 a", "ls -- -x", "lsof -i:80 -P -n" };
    static const char *const NO[] = { "", " ", "rm -rf /", "df; rm x", "df && rm x", "df | sh", "df > x", "df\nrm x", "cat <x", "cat $(rm x)", "cat `rm x`", "cat $x", "ls *", "ls ~", "ls a?", "ls {a,b}",
        "cat \"$(rm x)\"", "cat \"`rm x`\"", "cat \"a\\\"b\"", "cat 'a", "cat \"a", "X=1 df", "PATH=. df", "/bin/df", "./df", "'df'", "d'f'", "\\df", "df # x", "! df", "df\r", "df \x7f", "df \xc2\xa0x",
        "systemctl restart nginx", "systemctl -p show restart x", "systemctl --type show stop x", "systemctl -H root@b status", "systemctl --host=b status x", "systemctl status -H b",
        "journalctl --vacuum-size=1", "journalctl --vac=1", "journalctl --rotate", "journalctl \"--vacuum-time=1s\"", "journalctl --cursor-file=x", "journalctl -fD/x", "docker exec web sh", "docker -H tcp://x ps",
        "docker rm web", "docker", "git push", "git -c core.pager=x log", "git diff --output=x", "git log --ext-diff", "git --exec-path=. status", "git -C --exec-path=x status", "git branch x", "git",
        "date -s 1", "date 010100002030", "date --set=1", "hostname evil", "hostname -F x", "ss -K", "ss -tK", "ss --ki", "ss -D x", "dmesg -c", "dmesg -Tc", "dmesg --clear", "tree -o x", "file -C -m x",
        "service ../../tmp/x status", "service nginx restart", "service --status-all", "crontab -r", "crontab x", "crontab -l -r", "rpm -i x", "rpm -q --pipe x", "rpm -U x", "rpm --eval x", "ip link set eth0 down",
        "ip -b x", "ip -batch x", "ip a add 1 dev e", "ip route flush cache", "ip netns exec x sh", "find / -delete", "env sh", "xargs rm", "sudo df", "command rm", "exec df", "sort -o x y", "less x", "awk x", "sed x",
        "cat /dev/watchdog", "cat //dev/sda", "cat /x/../dev/sda", "cat /dev/./sda", "head -c1 dev/sda", "grep --file=/dev/sda x", "kubectl delete pod x", "kubectl --kubeconfig x get", "kubectl get --raw /x", "dpkg -i x", "dpkg -lP x", "apt install x",
        "apt -o x=y list", "timedatectl set-time 1", "hostnamectl set-hostname x", "hostnamectl status x", "zcat -S x", "top -b -W", "ls ^a", "test x -a ( )", "lsof -D x" };
    for (size_t i = 0; i < sizeof YES / sizeof *YES; i++) if (!ro(YES[i])) { fprintf(stderr, "readonly: asked: %s\n", YES[i]); CHECK(0); }
    for (size_t i = 0; i < sizeof NO / sizeof *NO; i++) if (ro(NO[i])) { fprintf(stderr, "readonly: let by: %s\n", NO[i]); CHECK(0); }
    CHECK(!yc_ssh_readonly("df\0x", 4, NULL));
    CHECK(yc_ssh_readonly("cat a", 5, "/srv/devel") && !yc_ssh_readonly("cat a", 5, "/dev") && !yc_ssh_readonly("cat a", 5, "/dev/") && !yc_ssh_readonly("cat a", 5, "/x/dev/input"));
    char big[YC_READONLY_MAX + 8];
    memset(big, 'a', sizeof big);
    memcpy(big, "cat ", 4);
    CHECK(yc_ssh_readonly(big, YC_READONLY_MAX, NULL) && !yc_ssh_readonly(big, YC_READONLY_MAX + 1, NULL));
}

void test_ssh(void) { address(); asks(); whys(); config(); wrap(); readonly(); own(); sudo_wrap(); plain(); }
