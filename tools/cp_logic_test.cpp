// Host unit test for src/cphud/hud/cp_logic.{h,cpp}. Run: make cp_logic_test
#include "hud/cp_logic.h"

#include <stdio.h>
#include <string.h>

using namespace hudlogic;

static int g_checks = 0, g_fail = 0;
#define CHECK(cond, ...) do { g_checks++; if (cond) { printf("ok   %s\n", #cond); } else { g_fail++; \
    printf("FAIL %s:%d  %s  ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define CHECK_EQ(a, b) do { long long _a = (long long)(a), _b = (long long)(b); g_checks++; \
    if (_a == _b) printf("ok   %s == %lld\n", #a, _b); else { g_fail++; \
    printf("FAIL %s:%d  %s = %lld, want %lld\n", __FILE__, __LINE__, #a, _a, _b); } } while (0)
#define CHECK_STR(a, b) do { const char *_a = (a), *_b = (b); g_checks++; \
    if (strcmp(_a, _b) == 0) printf("ok   %s == \"%s\"\n", #a, _b); else { g_fail++; \
    printf("FAIL %s:%d  %s = \"%s\", want \"%s\"\n", __FILE__, __LINE__, #a, _a, _b); } } while (0)

static void t_unit()
{
    struct { uint32_t in, out; } t[] = {{1, 1}, {2, 3}, {3, 3}, {4, 2}, {5, 2}, {6, 5}, {0, 0}, {7, 0}, {0xFFFFFFFFu, 0}};
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) CHECK_EQ(map_distance_unit(t[i].in), t[i].out);
}

int main()
{
    t_unit();
    printf("\n%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
