#define _GNU_SOURCE
#include <dlfcn.h>
#include <elf.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define STOCK_UIA "/jci/mmui/uia/libjciuiasystem.so"

enum {
    STOCK_OPEN = 0xcb18,
    STOCK_TEXT_END = 0x6f79c,
};

struct patch_region {
    unsigned int offset;
    size_t length;
    const char *stock;
    const char *replacement;
};

#include "patch_data.h"

#define REGION_COUNT (sizeof(patch_regions) / sizeof(patch_regions[0]))
#define DIAG(text) ((void)write(STDERR_FILENO, "radio-autoplay: " text "\n", sizeof("radio-autoplay: " text "\n") - 1))

static pthread_once_t resolver_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t patch_lock = PTHREAD_MUTEX_INITIALIZER;
static void *(*stock_dlopen)(const char *, int);

static void resolve_dlopen(void)
{
    stock_dlopen = (void *(*)(const char *, int))dlsym(RTLD_NEXT, "dlopen");
}

static int has_stock_text_layout(const unsigned char *image)
{
    const Elf32_Ehdr *eh = (const Elf32_Ehdr *)image;
    if (memcmp(eh->e_ident, ELFMAG, SELFMAG) || eh->e_ident[EI_CLASS] != ELFCLASS32 ||
        eh->e_ident[EI_DATA] != ELFDATA2LSB || eh->e_type != ET_DYN || eh->e_machine != EM_ARM ||
        eh->e_phentsize != sizeof(Elf32_Phdr) || eh->e_phnum != 4 ||
        eh->e_phoff != sizeof(Elf32_Ehdr))
        return 0;

    const Elf32_Phdr *ph = (const Elf32_Phdr *)(image + eh->e_phoff);
    return ph->p_type == PT_LOAD && ph->p_flags == (PF_R | PF_X) &&
           ph->p_offset == 0 && ph->p_vaddr == 0 &&
           ph->p_filesz == STOCK_TEXT_END && ph->p_memsz == STOCK_TEXT_END;
}

static void copy_regions(unsigned char *image, int use_replacement)
{
    size_t i;
    for (i = 0; i < REGION_COUNT; ++i) {
        const struct patch_region *region = &patch_regions[i];
        char *target = (char *)image + region->offset;
        memcpy(target, use_replacement ? region->replacement : region->stock, region->length);
        __builtin___clear_cache(target, target + region->length);
    }
}

static void patch_loaded_uia(void *handle)
{
    Dl_info info;
    void *open_entry = dlsym(handle, "UIA_SYSTEM_Open");
    if (!open_entry || !dladdr(open_entry, &info) || !info.dli_fbase ||
        !info.dli_fname || strcmp(info.dli_fname, STOCK_UIA) ||
        (uintptr_t)open_entry - (uintptr_t)info.dli_fbase != STOCK_OPEN ||
        !has_stock_text_layout(info.dli_fbase)) {
        DIAG("stock UIA layout mismatch");
        return;
    }

    unsigned char *image = info.dli_fbase;
    int is_stock = 1;
    int is_patched = 1;
    size_t i;
    for (i = 0; i < REGION_COUNT; ++i) {
        const struct patch_region *region = &patch_regions[i];
        const unsigned char *target = image + region->offset;
        is_stock &= memcmp(target, region->stock, region->length) == 0;
        is_patched &= memcmp(target, region->replacement, region->length) == 0;
    }
    if (is_patched)
        return;
    if (!is_stock) {
        DIAG("stock UIA instruction mismatch");
        return;
    }

    long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0) {
        DIAG("cannot determine page size");
        return;
    }

    const struct patch_region *first = &patch_regions[0];
    const struct patch_region *last = &patch_regions[REGION_COUNT - 1];
    uintptr_t start = (uintptr_t)image + first->offset;
    uintptr_t end = (uintptr_t)image + last->offset + last->length;
    start -= start % (uintptr_t)page_size;
    end += ((uintptr_t)page_size - end % (uintptr_t)page_size) % (uintptr_t)page_size;
    void *pages = (void *)start;
    size_t length = end - start;
    // Keep executable permission until the original protection is restored.
    // The stock loader has not called UIA_SYSTEM_Open for this handle yet.
    if (mprotect(pages, length, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        DIAG("cannot enable writes to UIA code");
        return;
    }

    copy_regions(image, 1);
    if (mprotect(pages, length, PROT_READ | PROT_EXEC) != 0) {
        copy_regions(image, 0);
        if (mprotect(pages, length, PROT_READ | PROT_EXEC) != 0)
            DIAG("stock instructions restored but UIA mapping protection restore failed");
        else
            DIAG("UIA protection restore failed, stock instructions restored");
        return;
    }
    DIAG("applied to loaded MMUI System");
}

__attribute__((visibility("default")))
void *dlopen(const char *filename, int flags)
{
    pthread_once(&resolver_once, resolve_dlopen);
    if (!stock_dlopen) {
        DIAG("cannot resolve stock dlopen");
        return NULL;
    }

    void *handle = stock_dlopen(filename, flags);
    if (handle && filename && strcmp(filename, STOCK_UIA) == 0) {
        int saved_errno = errno;
        pthread_mutex_lock(&patch_lock);
        patch_loaded_uia(handle);
        pthread_mutex_unlock(&patch_lock);
        errno = saved_errno;
    }
    return handle;
}
