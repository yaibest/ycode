/* The client of a core (plan 17, docs/design/mobile/mobile.md, docs/mobile.md): what a window and the phone apps share
 * to reach a core and keep copies of what it computes. Below ui/ (which may include it), above base, proto, text,
 * syntax and os; never core, ui or CUI (tools/check-deps.sh). Its files:
 *
 *   res.c         the copies of resources (res.h): subscribed while used, kept a while after, versions, the cache
 *   link_npf.c    the link to a remote core through libnpf (link_npf.h), direct or through a platform (YCODE_NPF builds)
 *   owntool.c     a call of one of YCode's own tools, read from its item: which tool, what it was about (owntool.h)
 *   ownsay.c      ... what its row says: text ids and what goes into them, never words of its own (ownsay.h)
 *   ownask.c      ... a request to call one: every argument as a row (ownask.h)
 *   msgcard.c     the cards of a message another conversation sent (msgcard.h)
 *   rtools.c      the files and the ports of a remote environment: libyremote's engines joined to CMD_TOOLS (rtools.h;
 *                 builds with YC_HAVE_TOOLS)
 *
 * The phone apps' library (ycode_client, include/ycode_client.h), on top of those; the window does not use these:
 *
 *   api.c         include/ycode_client.h: the library's thread and loop, the inbox, the views used and their documents
 *   store.c       the environment catalog a phone keeps itself (store.h): routes, platforms, identities
 *   model.c       the read model of projects, threads and items (model.h), what the views write out
 *   views.c       the views' JSON documents, a key per screen (views.h)
 *   toolrow.c     what a tool call's row says and a run of them, the window's rule (toolrow.h)
 *   viewcache.c   the display cache: the views' last documents on disk, shown till the live ones come (viewcache.h)
 *   cmds.c        the apps' commands, JSON into CMD_* or the client's own operations (cmds.h)
 *   desk.c        the remote desktop and files: what the computer has, the one-time grant asked for (desk.h)
 *   term.c        the terminals' bytes for the app to read, their offsets and acks (term.h)
 */
#ifndef YC_CLIENT_H
#define YC_CLIENT_H
#endif
