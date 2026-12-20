/* Memory by lifetime (CLAUDE.md: 按生命周期分配), for a job that goes through big buffers and many parses (the usage
 * statistics' index): what it allocates from a zone goes back to the system when freed, whatever the allocator would
 * keep. A block of YB_MZONE_BIG or more is its own mapping (mmap, VirtualAlloc), unmapped when freed; smaller ones are
 * malloc's. The default allocator keeps freed large blocks for reuse (macOS 26's xzone malloc in a cache shared by
 * every zone, counted in the footprint): 46 MB after the first index of 12 GB of logs, against 17 MB without.
 * A zone is used by one thread at a time; yb_mem_trim by any. (memzone_posix.c, memzone_win.c) */
#ifndef YB_MEMZONE_H
#define YB_MEMZONE_H

#include <stddef.h>

#define YB_MZONE_BIG (128u << 10)

typedef struct yb_mzone yb_mzone;
yb_mzone *yb_mzone_new(void);
void *yb_mzone_alloc(yb_mzone *z, size_t n);              /* NULL: out of memory */
void *yb_mzone_realloc(yb_mzone *z, void *p, size_t n);   /* NULL: out of memory (p stays) */
void yb_mzone_free(yb_mzone *z, void *p);                  /* NULL: nothing */
void yb_mzone_destroy(yb_mzone *z);                        /* its blocks must have been freed; the allocator trimmed */
size_t yb_mzone_mapped(const yb_mzone *z);                 /* bytes mapped now, for the counts */

void yb_mem_trim(void);   /* memory freed but kept by the default allocator handed back, as much as it can */

/* the mapping primitives (each platform's file) */
void *yb_mzone_map(size_t n);
void yb_mzone_unmap(void *p, size_t n);

#endif
