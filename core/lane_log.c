/* lane_log: xem lane_log.h. Chỉ dùng libc thuần (open/write/rename/snprintf). */
#include "lane_log.h"
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/types.h>

int lane_log_format(char *out, size_t cap, const LaneLogRec *r)
{
    if (!out || cap == 0) return 0;
    out[0] = '\0';
    if (!r) return 0;
    int n = snprintf(out, cap, "t=%ld src=%s pos=%.6f,%.6f hdg=%d seg=%u lim=%d mode=%d ",
                     r->epoch, r->src ? r->src : "?", r->lat, r->lon, r->hdg, r->seg, r->lim, r->mode);
    if (n < 0) { out[0] = '\0'; return 0; }
    if ((size_t)n >= cap) return (int)(cap - 1);
    if (!r->have_lane) {
        int m = snprintf(out + n, cap - (size_t)n, "ahead=none\n");
        if (m < 0) return n;
        n += m;
    } else {
        char ds[16 * 4 + 1];
        size_t p = 0;
        int cnt = r->lanes < 0 ? 0 : (r->lanes > 16 ? 16 : r->lanes);
        ds[0] = '\0';
        for (int i = 0; i < cnt; i++) {
            int k = snprintf(ds + p, sizeof ds - p, "%s%u", i ? ":" : "", (unsigned)r->dirs[i]);
            if (k < 0 || (size_t)k >= sizeof ds - p) break;
            p += (size_t)k;
        }
        int m = snprintf(out + n, cap - (size_t)n,
                         "ahead=lane dist=%dm seg300=%u node=%d npos=%.6f,%.6f nbrg=%.1f lanes=%d dirs=%s\n",
                         r->dist_m, r->seg300, r->node_idx, r->nlat, r->nlon, r->nbrg, r->lanes, ds);
        if (m < 0) return n;
        n += m;
    }
    if ((size_t)n >= cap) n = (int)(cap - 1);
    out[n] = '\0';
    return n;
}

void lane_log_append(const char *path, const char *line, size_t rotate_at)
{
    if (!path || !line) return;
    size_t len = strlen(line);
    if (len == 0) return;
    if (rotate_at > 0) {
        struct stat st;
        if (stat(path, &st) == 0 && st.st_size >= 0 && (size_t)st.st_size >= rotate_at) {
            char old[512];
            int k = snprintf(old, sizeof old, "%s.1", path);
            if (k > 0 && (size_t)k < sizeof old) (void)rename(path, old);
        }
    }
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return;
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, line + off, len - off);
        if (w < 0) { if (errno == EINTR) continue; break; }
        if (w == 0) break;
        off += (size_t)w;
    }
    (void)close(fd);
}
