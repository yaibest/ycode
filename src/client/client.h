/* The client of a core (plan 17, docs/design/mobile/mobile.md): what a window and the phone apps share to reach a
 * core and keep copies of what it computes. Below ui/ (which may include it), above base, proto, text, syntax and os;
 * never core, ui or CUI (tools/check-deps.sh). Its files:
 *
 *   res.c         the copies of resources (res.h): subscribed while used, kept a while after, versions, the cache
 *   link_npf.c    the link to a remote core through libnpf (link_npf.h), direct or through a platform (YCODE_NPF builds)
 */
#ifndef YC_CLIENT_H
#define YC_CLIENT_H
#endif
