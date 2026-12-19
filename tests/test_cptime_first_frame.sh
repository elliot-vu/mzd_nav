#!/bin/sh
set -eu

repo=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cc=${CC:-cc}

cat > "$work/gst.c" <<'EOF'
#include <assert.h>
#include <errno.h>
#include <string.h>

static int object;
static int (*probe)(void *, void *, void *);

void *gst_element_factory_make(const char *factory, const char *name)
{
    (void)name;
    errno = EAGAIN;
    return strcmp(factory, "fail") ? &object : 0;
}

void *gst_element_get_static_pad(void *owner, const char *name)
{
    assert(owner == &object && !strcmp(name, "sink"));
    return owner;
}

unsigned long gst_pad_add_buffer_probe(void *pad, int (*cb)(void *, void *, void *), void *data)
{
    assert(pad == &object && !data);
    probe = cb;
    return 1;
}

void gst_object_unref(void *owner)
{
    assert(owner == &object);
}

int mock_frame(void)
{
    return probe ? probe(&object, &object, 0) : 0;
}
EOF

cat > "$work/screen.c" <<'EOF'
#include <errno.h>
extern void *gst_element_factory_make(const char *, const char *);
extern int mock_frame(void);

int exercise(const char *factory)
{
    void *element = gst_element_factory_make(factory, 0);
    if (errno != EAGAIN || !element)
        return -1;
    return mock_frame();
}
EOF

cat > "$work/driver.c" <<'EOF'
#include <assert.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    assert(argc == 5);
    void *screen = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    assert(screen);
    int (*exercise)(const char *) = (int (*)(const char *))dlsym(screen, "exercise");
    assert(exercise);
    int expected = atoi(argv[3]);
    assert(exercise(argv[2]) == expected);
    assert(exercise(argv[2]) == expected);
    assert((access(argv[4], F_OK) == 0) == expected);
    return 0;
}
EOF

"$cc" -shared -fPIC -Wl,-soname,libgstreamer-0.10.so.0 -o "$work/libgstreamer-0.10.so.0" "$work/gst.c"
"$cc" -shared -fPIC -o "$work/libCarPlayPlatformScreen.so" "$work/screen.c" "$work/libgstreamer-0.10.so.0"
cp "$work/libCarPlayPlatformScreen.so" "$work/libOtherScreen.so"
"$cc" -o "$work/driver" "$work/driver.c" -ldl
"$cc" -Wall -Wextra -Werror -shared -fPIC -fvisibility=hidden \
    "-DCPTIME_FIRST_FRAME=\"$work/first-frame\"" \
    -o "$work/observer.so" "$repo/src/cptime/first_frame.c" -ldl
export LD_LIBRARY_PATH="$work"
export LD_PRELOAD="$work/observer.so"
"$work/driver" "$work/libCarPlayPlatformScreen.so" other 0 "$work/first-frame"
"$work/driver" "$work/libOtherScreen.so" mfw_v4lsink 0 "$work/first-frame"
"$work/driver" "$work/libCarPlayPlatformScreen.so" mfw_v4lsink 1 "$work/first-frame"
grep -Ex '[0-9]+' "$work/first-frame" >/dev/null
cp "$work/first-frame" "$work/original"
"$work/driver" "$work/libCarPlayPlatformScreen.so" mfw_v4lsink 1 "$work/first-frame"
cmp "$work/original" "$work/first-frame"
printf '%s\n' "CarPlay first-frame observer passed"
