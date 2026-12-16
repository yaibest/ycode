/* ycode: runs libnpf's path manager tests (unit/test_path_health.c, unit/test_path_decide.c: pure, on a fake clock),
 * the ones its patch 0003 touches; the rest of libnpf's unit tests need its own build (README.ycode.md). */
#include <stdio.h>

int test_path_health(void);
int test_path_decide(void);

int main(void)
{
    int health = test_path_health(), decide = test_path_decide();
    printf("npf path tests: path_health %d failed, path_decide %d failed\n", health, decide);
    return health || decide;
}
