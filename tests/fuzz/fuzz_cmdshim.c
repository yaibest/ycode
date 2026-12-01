/* npm's .cmd shims (base/cmdshim.c, L4): any bytes as a shim. What parses is a plain relative path that fits, with
 * no variables, quotes or cmd.exe operators left in it, ending in a script for node or an .exe. */
#include "base/cmdshim.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    char target[64];
    bool own = false;
    int kind = yc_cmdshim_parse((const char *)data, size, target, sizeof target, &own);
    if (kind == YC_SHIM_NONE) { if (target[0]) abort(); return 0; }
    size_t n = strlen(target);
    if (!n || n >= sizeof target) abort();
    if (strpbrk(target, "%\"&|<>^!")) abort();
    for (size_t i = 0; i < n; i++) if ((unsigned char)target[i] < 0x20) abort();
    if (kind != YC_SHIM_NODE && kind != YC_SHIM_EXE) abort();
    return 0;
}
