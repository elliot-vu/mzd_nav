// SPDX-License-Identifier: AGPL-3.0-or-later
// Pure logic of the Vietmap BLE receiver. See vmhud_logic.h.

#include "vmhud_logic.h"

#include <string.h>

namespace {

// Parses a decimal int token (optional '-'), whole token must be digits. Returns false on junk.
bool parse_int(const char *s, size_t n, long *out)
{
    if (n == 0 || n > 9) return false;
    size_t i = 0;
    bool neg = false;
    if (s[0] == '-') { neg = true; i = 1; if (n == 1) return false; }
    long v = 0;
    for (; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10 + (s[i] - '0');
    }
    *out = neg ? -v : v;
    return true;
}

// Parses an unsigned 32-bit decimal token (up to 10 digits, e.g. 4294967295).
bool parse_u32(const char *s, size_t n, uint32_t *out)
{
    if (n == 0 || n > 10) return false;
    uint64_t v = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10 + static_cast<uint64_t>(s[i] - '0');
    }
    if (v > 0xFFFFFFFFull) return false;
    *out = static_cast<uint32_t>(v);
    return true;
}

int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Percent-decodes s[0..n) into dst[dst_sz], stripping control chars (< 0x20)
// and truncating cleanly without splitting a multi-byte UTF-8 sequence.
void decode_pct_utf8(const char *s, size_t n, char *dst, size_t dst_sz)
{
    if (!dst || dst_sz == 0) return;
    char tmp[VMHUD_MAX_LEN];
    size_t tn = 0;
    for (size_t i = 0; i < n && tn < sizeof(tmp); ) {
        unsigned char b;
        if (s[i] == '%' && i + 2 < n) {
            int hi = hex_val(s[i + 1]);
            int lo = hex_val(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                b = static_cast<unsigned char>((hi << 4) | lo);
                i += 3;
            } else {
                b = static_cast<unsigned char>(s[i++]);
            }
        } else {
            b = static_cast<unsigned char>(s[i++]);
        }
        if (b < 0x20) continue;   // strip control chars (including NUL)
        tmp[tn++] = static_cast<char>(b);
    }
    if (tn >= dst_sz) {
        tn = dst_sz - 1;
        while (tn > 0 && (static_cast<unsigned char>(tmp[tn]) & 0xC0) == 0x80) tn--;
    }
    if (tn > 0) memcpy(dst, tmp, tn);
    dst[tn] = '\0';
}

} // namespace

// buf starts with "VMHUD1 ", len < VMHUD_MAX_LEN.
bool vmhud_parse_msg(const char *buf, size_t len, VmhudMsg *m)
{
    memset(m, 0, sizeof *m);
    m->ndist = VMHUD_NO_DIST;
    const char *p = buf + 7, *end = buf + len;
    while (p < end) {
        while (p < end && *p == ' ') p++;
        if (p >= end) break;
        // "st=" consumes the rest of the line
        if (end - p >= 3 && p[0] == 's' && p[1] == 't' && p[2] == '=') {
            size_t n = static_cast<size_t>(end - (p + 3));
            while (n > 0 && (p[3 + n - 1] == '\n' || p[3 + n - 1] == '\r')) n--;
            if (n >= sizeof m->street) {
                n = sizeof m->street - 1;
                // do not cut a UTF-8 sequence in the middle
                while (n > 0 && (static_cast<unsigned char>(p[3 + n]) & 0xC0) == 0x80) n--;
            }
            memcpy(m->street, p + 3, n);
            m->street[n] = 0;
            for (size_t i = 0; i < n; i++)                 // no control chars
                if (static_cast<unsigned char>(m->street[i]) < 0x20) m->street[i] = ' ';
            m->st_ok = true;
            break;
        }
        const char *q = p;
        while (q < end && *q != ' ' && *q != '\n' && *q != '\r') q++;
        const char *eq = static_cast<const char *>(memchr(p, '=', static_cast<size_t>(q - p)));
        if (eq) {
            size_t kl = static_cast<size_t>(eq - p), vl = static_cast<size_t>(q - eq - 1);
            long v;
            uint32_t uv;
            if (kl == 4 && memcmp(p, "link", 4) == 0) { if (parse_int(eq + 1, vl, &v)) { m->link = v; m->link_ok = true; } }
            else if (kl == 3 && memcmp(p, "lim", 3) == 0) { if (parse_int(eq + 1, vl, &v)) { m->lim = v; m->lim_ok = true; } }
            else if (kl == 4 && memcmp(p, "icon", 4) == 0) { if (parse_int(eq + 1, vl, &v)) { m->icon = v; m->icon_ok = true; } }
            else if (kl == 5 && memcmp(p, "ndist", 5) == 0) { if (parse_u32(eq + 1, vl, &uv)) { m->ndist = uv; m->ndist_ok = true; } }
            else if (kl == 2 && memcmp(p, "tr", 2) == 0) { decode_pct_utf8(eq + 1, vl, m->turn, sizeof m->turn); m->tr_ok = true; }
        }
        p = q;
        while (p < end && (*p == '\n' || *p == '\r')) p++;
    }
    return m->link_ok && (m->link == 0 || m->link == 1) && m->lim_ok && m->lim >= 0 && m->lim <= 255;
}

bool vmhud_parse_datagram(const char *buf, size_t len, VmhudMsg *m)
{
    if (len < 8 || len >= VMHUD_MAX_LEN) return false;
    if (memcmp(buf, "VMHUD1 ", 7) != 0) return false;
    return vmhud_parse_msg(buf, len, m);
}

int vmhud_age_s(long last_ble_ms, long now_ms)
{
    if (last_ble_ms == 0) return -1;
    long d = now_ms - last_ble_ms;
    return d < 0 ? 0 : static_cast<int>(d / 1000);
}

bool vmhud_nav_fresh(int valid, long at_ms, long now_ms)
{
    if (!valid) return false;
    long age = now_ms - at_ms;
    return !(age < 0 || age > 5000);
}

bool vmhud_has_nav(const VmhudMsg *m)
{
    return m->ndist != VMHUD_NO_DIST || m->turn[0] != '\0' || m->street[0] != '\0';
}
