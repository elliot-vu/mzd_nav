// Exercise the preload against the original CMU loader and UIA DSO.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct patch_region {
    unsigned int offset;
    size_t length;
    const char *stock;
    const char *replacement;
};
#include "patch_data.h"

#define UIA "/jci/mmui/uia/libjciuiasystem.so"

static void check(int condition, const char *description)
{
    if (!condition) {
        fprintf(stderr, "%s\n", description);
        exit(1);
    }
}

static void check_region_bytes(const unsigned char *base, const char *expect)
{
    size_t i;
    size_t count = sizeof(patch_regions) / sizeof(patch_regions[0]);
    for (i = 0; i < count; ++i) {
        const struct patch_region *region = &patch_regions[i];
        const char *bytes = strcmp(expect, "applied") == 0 ? region->replacement : region->stock;
        if (strcmp(expect, "mismatch") == 0 && i == count - 1) {
            check(base[region->offset] == ((unsigned char)bytes[0] ^ 1), "missing mismatch fixture");
            check(memcmp(base + region->offset + 1, bytes + 1, region->length - 1) == 0,
                  "mismatch region unexpectedly modified");
        } else {
            check(memcmp(base + region->offset, bytes, region->length) == 0,
                  "unexpected UIA instruction bytes");
        }
    }
}

static void check_protection(const unsigned char *base)
{
    FILE *maps = fopen("/proc/self/maps", "r");
    if (!maps)
        return; // Some chroot fixtures omit procfs.
    char line[512];
    while (fgets(line, sizeof(line), maps)) {
        unsigned long start, end;
        char permissions[5];
        if (sscanf(line, "%lx-%lx %4s", &start, &end, permissions) != 3)
            continue;
        if (strstr(line, "libjciuiasystem.so") &&
            start <= (unsigned long)(base + patch_regions[0].offset) &&
            end > (unsigned long)(base + patch_regions[0].offset)) {
            check(strcmp(permissions, "r-xp") == 0, "UIA code mapping left writable");
            fclose(maps);
            return;
        }
    }
    fclose(maps);
    // QEMU user mode may expose host mappings under a guest chroot.
    fprintf(stderr, "guest UIA permissions unavailable in /proc/self/maps\n");
}

int main(int argc, char **argv)
{
    check(argc == 2, "expected stock, applied, mismatch, or path");
    const char *expect = argv[1];
    const char *filename = UIA;
    if (strcmp(expect, "path") == 0) {
        filename = "/tmp/libjciuiasystem.so";
        expect = "stock";
    }

    void *bad = dlopen("/tmp/radio-no-such-library.so", RTLD_NOW);
    check(!bad && dlerror(), "failed dlopen did not retain its diagnostic");
    void *handle = dlopen(filename, RTLD_NOW);
    if (!handle) {
        const char *error = dlerror();
        fprintf(stderr, "UIA load failed: %s\n", error ? error : "(no loader error)");
        return 1;
    }
    void *open_entry = dlsym(handle, "UIA_SYSTEM_Open");
    check(open_entry != NULL, "stock Open not available");
    Dl_info info;
    check(dladdr(open_entry, &info) != 0, "cannot locate stock UIA base");
    const unsigned char *base = info.dli_fbase;
    check_region_bytes(base, expect);
    check_protection(base);
    void *again = dlopen(filename, RTLD_NOW);
    check(again == handle, "repeat dlopen returned unexpected handle");
    check_region_bytes(base, expect);
    check(dlclose(again) == 0 && dlclose(handle) == 0, "stock dlclose failed");
    printf("CMU loader probe passed (%s)\n", argv[1]);
    return 0;
}
