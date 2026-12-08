/* memzone.h's mapping and trim on macOS and Linux */
#include "os/memzone.h"
#include <sys/mman.h>
#ifdef __APPLE__
#include <malloc/malloc.h>
#elif defined(__GLIBC__)
#include <malloc.h>
#endif

void *yc_mzone_map(size_t n) {
    void *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    return p == MAP_FAILED ? NULL : p;
}

void yc_mzone_unmap(void *p, size_t n) { munmap(p, n); }

void yc_mem_trim(void) {
#ifdef __APPLE__
    malloc_zone_pressure_relief(NULL, 0);
#elif defined(__GLIBC__)
    malloc_trim(0);
#endif
}
