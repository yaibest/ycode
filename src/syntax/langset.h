/* Inside the syntax library: what a language set is (lang.c looks in one, langfile.c builds one). See syntax.h. */
#ifndef YB_LANGSET_H
#define YB_LANGSET_H

#include "syntax/syntax.h"

struct yb_syn_set {
    uint64_t version;
    int count;                          /* languages, at most YB_SYN_LANG_MAX */
    const yb_language *const *langs;    /* by index: the built-in ones first, then the person's new ones */
    const short *order;                 /* the indexes in the order a name is looked for (the person's first); NULL: 0..count */
    int nuser;                          /* how many of order are the person's (new or changed) */
    struct yb_syn_chunk *mem;           /* everything above and the languages' strings and lists, freed at once */
};

#endif
