/*
 * Keep the pipeline cache folder under a size.
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Plain C, so that the Linux tests run it.
 */
#ifndef R300_CACHE_TRIM_H
#define R300_CACHE_TRIM_H

#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* What the cache may hold on disk, one archive per pipeline. */
#define R300_CACHE_LIMIT (256ull << 20)

/*
 * Bytes held by the cache's own files (archives, and temporaries a killed
 * run left), and the path of the one used longest ago.  Other files in the
 * folder are neither counted nor touched.
 */
static inline uint64_t r300_cache_scan(const char *dir, char *oldest,
                                       size_t size)
{
    uint64_t total = 0;
    time_t when = 0;
    struct dirent *e;
    DIR *d = opendir(dir);

    oldest[0] = 0;
    if (!d) {
        return 0;
    }
    while ((e = readdir(d))) {
        const char *bin = strstr(e->d_name, ".bin");
        char path[1024];
        struct stat st;

        if (!bin || (bin[4] && strncmp(bin + 4, ".tmp-", 5)) ||
            snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) >=
            (int)sizeof(path) ||
            lstat(path, &st) || !S_ISREG(st.st_mode)) {
            continue;
        }
        total += st.st_size;
        if (!oldest[0] || st.st_mtime < when) {
            when = st.st_mtime;
            snprintf(oldest, size, "%s", path);
        }
    }
    closedir(d);
    return total;
}

/*
 * Over the limit, remove the files used longest ago until three quarters of
 * it are left, so that the folder is not emptied one file per new shader.
 * Returns the number of files removed.
 */
static inline unsigned r300_cache_trim(const char *dir, uint64_t limit)
{
    char oldest[1024];
    unsigned removed = 0;

    if (r300_cache_scan(dir, oldest, sizeof(oldest)) <= limit) {
        return 0;
    }
    while (r300_cache_scan(dir, oldest, sizeof(oldest)) > limit / 4 * 3 &&
           !unlink(oldest)) {
        removed++;
    }
    return removed;
}

#endif
