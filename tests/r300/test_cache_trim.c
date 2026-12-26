/*
 * The pipeline cache's size bound.  SPDX-License-Identifier: GPL-2.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <stdlib.h>
#include <utime.h>
#include "../../hw/display/r300/r300_cache_trim.h"

static char dir[] = "/tmp/r300-trim-XXXXXX";

static void put(const char *name, size_t len, time_t when)
{
    char path[256];
    struct utimbuf t = { when, when };
    FILE *f;

    snprintf(path, sizeof(path), "%s/%s", dir, name);
    f = fopen(path, "w");
    assert(f);
    while (len--) {
        fputc('x', f);
    }
    fclose(f);
    assert(!utime(path, &t));
}

static int there(const char *name)
{
    char path[256];

    snprintf(path, sizeof(path), "%s/%s", dir, name);
    return !access(path, F_OK);
}

int main(void)
{
    static const char *const names[] = {
        "a.bin", "b.bin", "c.bin", "d.bin.tmp-7", "notes.txt", "e.binary"
    };
    char oldest[1024], path[256];
    unsigned i;

    assert(mkdtemp(dir));
    put("notes.txt", 500, 1);
    put("e.binary", 500, 1);
    put("b.bin", 40, 200);
    put("a.bin", 40, 100);
    put("d.bin.tmp-7", 10, 50);
    put("c.bin", 40, 300);

    assert(r300_cache_scan(dir, oldest, sizeof(oldest)) == 130);
    assert(strstr(oldest, "/d.bin.tmp-7"));

    /* at the limit nothing goes */
    assert(r300_cache_trim(dir, 130) == 0);

    /* over it: oldest first, down to three quarters (90) */
    assert(r300_cache_trim(dir, 120) == 2);
    assert(!there("d.bin.tmp-7") && !there("a.bin"));
    assert(there("b.bin") && there("c.bin"));
    assert(there("notes.txt") && there("e.binary"));
    assert(r300_cache_scan(dir, oldest, sizeof(oldest)) == 80);

    assert(r300_cache_trim("/nonexistent-r300", 0) == 0);

    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
        unlink(path);
    }
    assert(!rmdir(dir));
    puts("cache trim: ok");
    return 0;
}
