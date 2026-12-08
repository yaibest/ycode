/* memzone.h's mapping and trim on Windows */
#include "os/memzone.h"
#include <malloc.h>
#include <windows.h>

void *yc_mzone_map(size_t n) { return VirtualAlloc(NULL, n, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); }
void yc_mzone_unmap(void *p, size_t n) { (void)n; VirtualFree(p, 0, MEM_RELEASE); }
void yc_mem_trim(void) { _heapmin(); }
