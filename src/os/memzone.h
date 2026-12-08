/* Memory by lifetime (CLAUDE.md: 按生命周期分配), for a job that goes through big buffers and many parses (the usage
 * statistics' index): what it allocates from a zone goes back to the system when freed, whatever the allocator would
 * keep. A block of YC_MZONE_BIG or more is its own mapping (mmap, VirtualAlloc), unmapped when freed; smaller ones are
 * malloc's. The default allocator keeps freed large blocks for reuse (macOS 26's xzone malloc in a cache shared by
 * every zone, counted in the footprint): 46 MB after the first index of 12 GB of logs, against 17 MB without.
 * A zone is used by one thread at a time; yc_mem_trim by any. (memzone_posix.c, memzone_win.c) */
#ifndef YC_MEMZONE_H
#define YC_MEMZONE_H

#include <stddef.h>

#define YC_MZONE_BIG (128u << 10)

typedef struct yc_mzone yc_mzone;
yc_mzone *yc_mzone_new(void);
void *yc_mzone_alloc(yc_mzone *z, size_t n);              /* NULL: out of memory */
void *yc_mzone_realloc(yc_mzone *z, void *p, size_t n);   /* NULL: out of memory (p stays) */
void yc_mzone_free(yc_mzone *z, void *p);                  /* NULL: nothing */
void yc_mzone_destroy(yc_mzone *z);                        /* its blocks must have been freed; the allocator trimmed */
size_t yc_mzone_mapped(const yc_mzone *z);                 /* bytes mapped now, for the counts */

void yc_mem_trim(void);   /* memory freed but kept by the default allocator handed back, as much as it can */

/* the mapping primitives (each platform's file) */
void *yc_mzone_map(size_t n);
void yc_mzone_unmap(void *p, size_t n);

#endif
