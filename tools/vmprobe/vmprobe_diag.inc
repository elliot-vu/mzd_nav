// SPDX-License-Identifier: AGPL-3.0-or-later
// VMPROBE_DIAG build (libvmprobe_diag.so). diag/carplayd mode: signal handlers + exit logging only.
// safe/jciCARPLAY mode (v6): passive msgrcv tap (ring + worker thread -> msg.log) + fb1 sampler; NO signal handlers.
// Included by vmprobe.cpp when -DVMPROBE_DIAG.
#include <linux/fb.h>
#include <sys/ioctl.h>
#include <sys/statvfs.h>
#include <sys/resource.h>
namespace {

bool g_dg_armed = false;
int  g_dg_ctor_pid = 0;

long dg_up_ms()                         // CLOCK_MONOTONIC via syscall, no static state
{
    struct timespec ts;
    if (syscall(SYS_clock_gettime, 1, &ts) != 0) return -1;
    return static_cast<long>(ts.tv_sec) * 1000L + ts.tv_nsec / 1000000L;
}

struct DB { char b[512]; int n; };
void db_s(DB *r, const char *s) { while (*s && r->n < static_cast<int>(sizeof r->b) - 1) r->b[r->n++] = *s++; }
void db_dec(DB *r, long v)
{
    char t[24]; int n = 0;
    unsigned long u = v < 0 ? 0ul - static_cast<unsigned long>(v) : static_cast<unsigned long>(v);
    do { t[n++] = static_cast<char>('0' + u % 10); u /= 10; } while (u && n < 22);
    if (v < 0) db_s(r, "-");
    while (n && r->n < static_cast<int>(sizeof r->b) - 1) r->b[r->n++] = t[--n];
}
void db_hex(DB *r, unsigned long v)
{
    static const char H[] = "0123456789abcdef";
    db_s(r, "0x");
    for (int i = static_cast<int>(sizeof v) * 8 - 4; i >= 0; i -= 4) {
        char c = H[(v >> i) & 15];
        if (r->n < static_cast<int>(sizeof r->b) - 1) r->b[r->n++] = c;
    }
}
void db_app(const char *path, const char *b, int n)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0) return;
    if (write(fd, b, n) < 0) { /* ignore */ }
    close(fd);
}
const char *dg_dir()
{
#ifdef VMPROBE_HOSTTEST
    const char *e = getenv("VMPROBE_DIR");
    if (e && *e) return e;
#endif
    return "/data_persist/vmprobe";
}
void dpath(char *out, size_t cap, const char *name)     // dir + "/" + name (async-signal-safe, truncating)
{
    size_t n = 0;
    for (const char *d = dg_dir(); *d && n + 1 < cap; ) out[n++] = *d++;
    if (n + 1 < cap) out[n++] = '/';
    for (const char *f = name; *f && n + 1 < cap; ) out[n++] = *f++;
    out[n] = 0;
}
bool dg_app_dir(const char *name, const char *b, int n)
{
    char p[256]; dpath(p, sizeof p, name);
    int fd = open(p, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0) return false;
    bool ok = write(fd, b, static_cast<size_t>(n)) == n;
    close(fd);
    return ok;
}
void db_emit(DB *r)                     // async-signal-safe
{
    db_s(r, "\n");
    db_app("/tmp/vmprobe_diag.log", r->b, r->n);
    dg_app_dir("diag.log", r->b, r->n);
}
void db_head(DB *r, const char *what)   // "<up_ms> pid=.. <what>"
{
    r->n = 0;
    db_dec(r, dg_up_ms()); db_s(r, " up_ms pid="); db_dec(r, getpid());
    db_s(r, " tid="); db_dec(r, syscall(SYS_gettid)); db_s(r, " "); db_s(r, what);
}

const char *sig_name(int s)
{
    switch (s) {
    case SIGSEGV: return "SEGV"; case SIGBUS: return "BUS"; case SIGILL: return "ILL"; case SIGFPE: return "FPE";
    case SIGABRT: return "ABRT"; case SIGPIPE: return "PIPE"; case SIGTERM: return "TERM"; case SIGHUP: return "HUP";
    case SIGINT: return "INT"; case SIGQUIT: return "QUIT"; case SIGUSR1: return "USR1"; case SIGUSR2: return "USR2";
    case SIGALRM: return "ALRM"; case SIGXCPU: return "XCPU"; case SIGXFSZ: return "XFSZ"; case SIGVTALRM: return "VTALRM";
    case SIGPROF: return "PROF"; case SIGSYS: return "SYS"; case SIGTRAP: return "TRAP";
#ifdef SIGSTKFLT
    case SIGSTKFLT: return "STKFLT";
#endif
#ifdef SIGPWR
    case SIGPWR: return "PWR";
#endif
    }
    return "?";
}

const int kSigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGPIPE, SIGTERM, SIGHUP, SIGINT, SIGQUIT, SIGUSR1,
                      SIGUSR2, SIGALRM, SIGXCPU, SIGXFSZ, SIGVTALRM, SIGPROF, SIGSYS, SIGTRAP
#ifdef SIGSTKFLT
                      , SIGSTKFLT
#endif
#ifdef SIGPWR
                      , SIGPWR
#endif
};

extern "C" void dg_handler(int sig, siginfo_t *si, void *ucv)
{
    (void)ucv;
    int saved_errno = errno;
    DB r; db_head(&r, "SIGNAL ");
    db_s(&r, sig_name(sig)); db_s(&r, "("); db_dec(&r, sig); db_s(&r, ") si_code="); db_dec(&r, si ? si->si_code : -999);
    db_s(&r, " si_pid="); db_dec(&r, si ? si->si_pid : -1); db_s(&r, " si_uid="); db_dec(&r, si ? static_cast<long>(si->si_uid) : -1);
    if (si && (sig == SIGSEGV || sig == SIGBUS || sig == SIGILL || sig == SIGFPE)) {
        db_s(&r, " addr="); db_hex(&r, reinterpret_cast<unsigned long>(si->si_addr));
#if defined(__arm__)
        if (ucv) {
            const ucontext_t *uc = static_cast<const ucontext_t *>(ucv);
            db_s(&r, " pc="); db_hex(&r, uc->uc_mcontext.arm_pc);
            db_s(&r, " lr="); db_hex(&r, uc->uc_mcontext.arm_lr);
        }
#elif defined(__x86_64__) && defined(REG_RIP)
        if (ucv) {
            const ucontext_t *uc = static_cast<const ucontext_t *>(ucv);
            db_s(&r, " pc="); db_hex(&r, static_cast<unsigned long>(uc->uc_mcontext.gregs[REG_RIP]));
        }
#endif
    }
    db_emit(&r);
    errno = saved_errno;
    signal(sig, SIG_DFL);               // preserve the outcome: re-deliver with the default action
    raise(sig);
    // fault signals: returning re-executes the faulting instruction, now with SIG_DFL
}

void install_dg_handlers()
{
    for (size_t i = 0; i < sizeof kSigs / sizeof kSigs[0]; i++) {
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_sigaction = dg_handler;
        sa.sa_flags = SA_SIGINFO;
        sigemptyset(&sa.sa_mask);
        sigaction(kSigs[i], &sa, nullptr);
    }
}

typedef void (*exit_fn_t)(int);
exit_fn_t g_real_exit = nullptr, g_real__exit = nullptr, g_real_Exit = nullptr;

void dg_note_exit_call(const char *which, int code)
{
    if (!g_dg_armed) return;
    DB r; db_head(&r, which);
    db_s(&r, "("); db_dec(&r, code); db_s(&r, ") ppid="); db_dec(&r, getppid());
    db_emit(&r);
}

void dg_atfork_child()
{
    if (!g_dg_armed) return;
    DB r; db_head(&r, "forked child, parent ppid=");
    db_dec(&r, getppid()); db_s(&r, " ctor_pid="); db_dec(&r, g_dg_ctor_pid);
    db_emit(&r);
}

bool dg_is_carplayd()
{
    char b[256];
    ssize_t n = readlink("/proc/self/exe", b, sizeof b - 1);
    if (n > 0) {
        b[n] = 0;
        const char *base = strrchr(b, '/'); base = base ? base + 1 : b;
        if (!strcmp(base, "carplayd")) return true;
    }
    int fd = open("/proc/self/comm", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        char c[64]; ssize_t m = read(fd, c, sizeof c - 1);
        close(fd);
        if (m > 0) { c[m] = 0; c[strcspn(c, "\r\n")] = 0; if (!strcmp(c, "carplayd")) return true; }
    }
    return false;
}

void dg_loaded_note(const char *what)
{
    char exe[200] = "?", cm[48] = "?", line[600];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n > 0) exe[n] = 0;
    int fd = open("/proc/self/comm", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) { ssize_t m = read(fd, cm, sizeof cm - 1); close(fd); if (m > 0) { cm[m] = 0; cm[strcspn(cm, "\r\n")] = 0; } }
    const char *lp = getenv("LD_PRELOAD");
    int l = snprintf(line, sizeof line, "up_ms=%ld epoch=%ld pid=%d ppid=%d exe=%s comm=%s LD_PRELOAD=%s diag: %s\n",
                     dg_up_ms(), static_cast<long>(time(nullptr)), static_cast<int>(getpid()), static_cast<int>(getppid()),
                     exe, cm, lp ? lp : "(unset)", what);
    if (l > 0) db_app("/tmp/vmprobe_loaded.log", line, l > static_cast<int>(sizeof line) - 1 ? static_cast<int>(sizeof line) - 1 : l);
    if (l > 0 && g_dg_armed) db_app("/tmp/vmprobe_diag.log", line, l > static_cast<int>(sizeof line) - 1 ? static_cast<int>(sizeof line) - 1 : l);
}

// ---------------------------------------------------------------- jciCARPLAY mode: passive msgrcv tap + fb sampler (no signal handlers)
void fblog(const char *fmt, ...)
{
    char line[420];
    va_list ap; va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line - 1, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if (n > static_cast<int>(sizeof line) - 2) n = sizeof line - 2;
    line[n++] = '\n';
    dg_app_dir("fb.log", line, n);
    db_app("/tmp/vmprobe_diag.log", line, n);
}

// ---- fb sampler: fb1 visible page hash (16 bit) + yoffset every 15 s -> fb.log (NO screenshots / thumbnails)

// One sample of /dev/fb<idx>: logs geometry once (info=true) and the visible-page hash.
// Only the visible page is mapped (read-only).
void fb_sample(int idx, long up_s, bool info)
{
    char dev[24]; snprintf(dev, sizeof dev, "/dev/fb%d", idx);
    int fd = open(dev, O_RDONLY | O_CLOEXEC);
    if (fd < 0) { fblog("%ld s %s: open failed errno=%d", up_s, dev, errno); return; }
    struct fb_var_screeninfo vi; struct fb_fix_screeninfo fi;
    memset(&vi, 0, sizeof vi); memset(&fi, 0, sizeof fi);
    if (ioctl(fd, FBIOGET_VSCREENINFO, &vi) != 0 || ioctl(fd, FBIOGET_FSCREENINFO, &fi) != 0) {
        fblog("%ld s %s: FBIOGET_*SCREENINFO failed errno=%d", up_s, dev, errno);
        close(fd); return;
    }
    if (info)
        fblog("%ld s %s: id=%.16s xres=%u yres=%u xres_virtual=%u yres_virtual=%u yoffset=%u bpp=%u "
              "R=%u/%u G=%u/%u B=%u/%u line_length=%u smem_len=%u",
              up_s, dev, fi.id, vi.xres, vi.yres, vi.xres_virtual, vi.yres_virtual, vi.yoffset, vi.bits_per_pixel,
              vi.red.offset, vi.red.length, vi.green.offset, vi.green.length, vi.blue.offset, vi.blue.length,
              fi.line_length, fi.smem_len);
    if (idx != 1 || vi.xres == 0 || vi.yres == 0 || vi.xres > 4096 || vi.yres > 4096) { close(fd); return; }
    size_t byteoff = static_cast<size_t>(vi.yoffset) * fi.line_length;
    size_t need = static_cast<size_t>(vi.yres) * fi.line_length;
    if (byteoff + need > fi.smem_len) { fblog("%ld s %s: yoffset=%u beyond smem_len", up_s, dev, vi.yoffset); close(fd); return; }
    const long pg = sysconf(_SC_PAGESIZE);
    size_t al = byteoff - byteoff % static_cast<size_t>(pg);
    size_t partlen = byteoff - al + need;
    void *part = mmap(nullptr, partlen, PROT_READ, MAP_SHARED, fd, static_cast<off_t>(al));
    if (part == MAP_FAILED) { fblog("%ld s %s: mmap failed errno=%d", up_s, dev, errno); close(fd); return; }
    const unsigned char *base = static_cast<const unsigned char *>(part) + (byteoff - al);
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < need; i++) { h ^= base[i]; h *= 16777619u; }
    unsigned h16 = static_cast<unsigned>((h ^ (h >> 16)) & 0xffff);
    fblog("%ld s fb1 yoffset=%u hash=%04x", up_s, vi.yoffset, h16);
    munmap(part, partlen);
    close(fd);
}

std::atomic<int> g_fb_thread(0);
bool g_dg_jci = false;

void *fb_thread_main(void *)
{
    setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 10);
    struct timespec ts; ts.tv_sec = 30; ts.tv_nsec = 0;
#ifdef VMPROBE_HOSTTEST
    ts.tv_sec = 1;
#endif
    nanosleep(&ts, nullptr);
    mkdir(dg_dir(), 0755);
    for (int n = 0; n < 480; n++) {                     // 15 s * 480 = 2 h
        struct statvfs sv;
        if (statvfs(dg_dir(), &sv) == 0 &&
            static_cast<unsigned long long>(sv.f_bavail) * sv.f_frsize < 60ull * 1024 * 1024) {
            fblog("free space < 60 MB, stopping fb sampling");
            break;
        }
        long up = dg_up_ms() / 1000;
        if (n == 0) fb_sample(0, up, true);
        fb_sample(1, up, n == 0);
        ts.tv_sec = 15; ts.tv_nsec = 0;
        nanosleep(&ts, nullptr);
    }
    return nullptr;
}

void start_fb_thread()
{
    if (g_fb_thread.exchange(1)) return;
    pthread_attr_t at; pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 128 * 1024);
    pthread_t th;
    if (pthread_create(&th, &at, fb_thread_main, nullptr) == 0) pthread_detach(th);
    else g_fb_thread.store(0);
    pthread_attr_destroy(&at);
}

// ---------------------------------------------------------------- passive msgrcv tap
// The interposer chains to the real msgrcv (RTLD_NEXT) and NEVER alters data / return value / errno. After a successful
// return it copies <= 4 KB of the buffer into a 64-slot ring (trylock spin, drop + count when full or busy); a worker
// thread formats /data_persist/vmprobe/msg.log (cap 2 MB). Offsets in the log are relative to msgp (the same buffer
// src/cphud/nav.cpp reads: mt = (*(u32*)msgp) & 0xffff, i.e. the low 16 bits of the SysV mtype long; n = msgrcv return,
// payload size WITHOUT the mtype long).
const int kRingSlots = 64, kSlotMax = 4096, kMaxKeys = 64;
const long kMsgLogCap = 2 * 1024 * 1024;

struct MsgSlot { long up_ms; int msqid; long msgtyp; long n; int len; unsigned char data[kSlotMax]; };
MsgSlot g_ring[kRingSlots];
int g_ring_head = 0, g_ring_tail = 0;           // guarded by g_ring_lock
volatile int g_ring_lock = 0;
std::atomic<long> g_msg_drops(0);
std::atomic<int> g_msg_stop(0);                 // log cap reached
std::atomic<int> g_msg_thread(0);

typedef ssize_t (*msgrcv_fn_t)(int, void *, size_t, long, int);
msgrcv_fn_t g_real_msgrcv = nullptr;

struct MsgKey {
    bool used;
    unsigned mt; long n;
    uint32_t last_hash; long total, since, changed;
    long last_full_ms;
    int plen; unsigned char *prev;
};
MsgKey g_keys[kMaxKeys];
long g_msg_bytes = 0, g_last_sum_ms = 0, g_drops_reported = 0;
char g_msg_buf[48 * 1024];

uint32_t fnv32(const unsigned char *p, int n)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}

void msg_emit(const char *b, int n)
{
    if (n <= 0 || g_msg_stop.load()) return;
    if (g_msg_bytes + n > kMsgLogCap) {
        static const char m[] = "CAP reached (2 MB), msg logging stopped\n";
        dg_app_dir("msg.log", m, sizeof m - 1);
        g_msg_stop.store(1);
        return;
    }
    if (dg_app_dir("msg.log", b, n)) g_msg_bytes += n;
}

int hexdump(char *o, int cap, const unsigned char *d, int n)
{
    int w = 0;
    for (int i = 0; i < n && w < cap - 100; i += 16) {
        w += snprintf(o + w, static_cast<size_t>(cap - w), "  %04x:", i);
        for (int j = 0; j < 16; j++) {
            if (i + j < n) w += snprintf(o + w, static_cast<size_t>(cap - w), " %02x", d[i + j]);
            else w += snprintf(o + w, static_cast<size_t>(cap - w), "   ");
        }
        w += snprintf(o + w, static_cast<size_t>(cap - w), "  |");
        for (int j = 0; j < 16 && i + j < n; j++) { unsigned char c = d[i + j]; o[w++] = (c >= 0x20 && c < 0x7f) ? static_cast<char>(c) : '.'; }
        o[w++] = '|'; o[w++] = '\n';
    }
    return w;
}

// printable runs >= 3 chars: ASCII 0x20..0x7e and well-formed UTF-8 multibyte sequences
int strings_out(char *o, int cap, const unsigned char *d, int n)
{
    int w = 0, runs = 0;
    int i = 0;
    while (i < n && runs < 40 && w < cap - 260) {
        int s = i, chars = 0, j = i;
        while (j < n) {
            unsigned char c = d[j];
            int l = 0;
            if (c >= 0x20 && c < 0x7f) l = 1;
            else if (c >= 0xc2 && c <= 0xdf) l = 2;
            else if (c >= 0xe0 && c <= 0xef) l = 3;
            else if (c >= 0xf0 && c <= 0xf4) l = 4;
            if (!l || j + l > n) break;
            bool ok = true;
            for (int k = 1; k < l; k++) if ((d[j + k] & 0xc0) != 0x80) ok = false;
            if (!ok) break;
            j += l; chars++;
        }
        if (chars >= 3) {
            int len = j - s; if (len > 200) len = 200;
            w += snprintf(o + w, static_cast<size_t>(cap - w), "  STR off=%d: ", s);
            memcpy(o + w, d + s, static_cast<size_t>(len)); w += len;
            o[w++] = '\n'; runs++;
        }
        i = (j > i) ? j : i + 1;
    }
    return w;
}

void msg_summary(long now)
{
    int w = 0;
    for (int k = 0; k < kMaxKeys; k++) {
        MsgKey &K = g_keys[k];
        if (!K.used || K.since == 0) continue;
        w += snprintf(g_msg_buf + w, sizeof g_msg_buf - static_cast<size_t>(w),
                      "SUM up_ms=%ld mt=0x%04x n=%ld cnt=%ld changed=%ld total=%ld hash=%08x\n",
                      now, K.mt, K.n, K.since, K.changed, K.total, K.last_hash);
        K.since = 0; K.changed = 0;
        if (w > static_cast<int>(sizeof g_msg_buf) - 200) { msg_emit(g_msg_buf, w); w = 0; }
    }
    long dr = g_msg_drops.load();
    if (dr != g_drops_reported) {
        w += snprintf(g_msg_buf + w, sizeof g_msg_buf - static_cast<size_t>(w), "SUM up_ms=%ld DROPS total=%ld\n", now, dr);
        g_drops_reported = dr;
    }
    msg_emit(g_msg_buf, w);
}

void msg_process(const MsgSlot &s)
{
    const unsigned char *d = s.data;
    int len = s.len;
    const int hdr = static_cast<int>(sizeof(long));
    if (len < 4) return;
    unsigned mt = (static_cast<unsigned>(d[0]) | (static_cast<unsigned>(d[1]) << 8)) & 0xffff;   // LE: u32@0 & 0xffff
    long mtype = 0; memcpy(&mtype, d, sizeof mtype);
    uint32_t h = fnv32(d + (len > hdr ? hdr : 0), len > hdr ? len - hdr : 0);
    MsgKey *K = nullptr, *freeK = nullptr;
    for (int k = 0; k < kMaxKeys; k++) {
        if (g_keys[k].used) { if (g_keys[k].mt == mt && g_keys[k].n == s.n) { K = &g_keys[k]; break; } }
        else if (!freeK) freeK = &g_keys[k];
    }
    bool first = false;
    if (!K) {
        if (!freeK) return;                                  // key table full: ignore
        K = freeK; memset(K, 0, sizeof *K); K->used = true; K->mt = mt; K->n = s.n; first = true;
        K->prev = static_cast<unsigned char *>(malloc(kSlotMax));
    }
    K->total++; K->since++;
    if (!first && h == K->last_hash) return;                 // identical: count only
    K->changed++;
    int w = snprintf(g_msg_buf, sizeof g_msg_buf,
                     "MSG up_ms=%ld msqid=%d req=%ld mtype=%ld mt=0x%04x n=%ld cap=%d hash=%08x cnt=%ld%s\n",
                     s.up_ms, s.msqid, s.msgtyp, mtype, mt, s.n, len, h, K->total, first ? " NEW" : "");
    bool full = first || (s.up_ms - K->last_full_ms >= 10000);   // full hexdump at most once per 10 s per key
    if ((mt == 0x8058 || mt == 0x8059) && K->prev && !first && K->plen == len) {
        // compact diff vs previous message of the same key (offsets relative to msgp)
        w += snprintf(g_msg_buf + w, sizeof g_msg_buf - static_cast<size_t>(w), "  DIFF:");
        int cnt = 0;
        for (int i = 0; i < len; i++) {
            if (d[i] == K->prev[i]) continue;
            if (cnt++ < 96 && w < static_cast<int>(sizeof g_msg_buf) - 400)
                w += snprintf(g_msg_buf + w, sizeof g_msg_buf - static_cast<size_t>(w), " %x:%02x>%02x", i, K->prev[i], d[i]);
        }
        w += snprintf(g_msg_buf + w, sizeof g_msg_buf - static_cast<size_t>(w), " (%d bytes differ)\n", cnt);
    } else if (K->prev && !first && K->plen == len) {
        int cnt = 0;
        w += snprintf(g_msg_buf + w, sizeof g_msg_buf - static_cast<size_t>(w), "  DIFF:");
        for (int i = 0; i < len; i++) {
            if (d[i] == K->prev[i]) continue;
            if (cnt++ < 32) w += snprintf(g_msg_buf + w, sizeof g_msg_buf - static_cast<size_t>(w), " %x:%02x>%02x", i, K->prev[i], d[i]);
        }
        w += snprintf(g_msg_buf + w, sizeof g_msg_buf - static_cast<size_t>(w), " (%d bytes differ)\n", cnt);
    }
    if (full) {
        K->last_full_ms = s.up_ms;
        w += hexdump(g_msg_buf + w, static_cast<int>(sizeof g_msg_buf) - w - 12000, d, len);
        w += strings_out(g_msg_buf + w, static_cast<int>(sizeof g_msg_buf) - w, d, len);
    }
    msg_emit(g_msg_buf, w);
    K->last_hash = h;
    if (K->prev) { memcpy(K->prev, d, static_cast<size_t>(len)); K->plen = len; }
}

bool ring_pop(MsgSlot *out)
{
    while (__sync_lock_test_and_set(&g_ring_lock, 1)) sched_yield();
    bool got = false;
    if (g_ring_tail != g_ring_head) {
        const MsgSlot &s = g_ring[g_ring_tail];
        out->up_ms = s.up_ms; out->msqid = s.msqid; out->msgtyp = s.msgtyp; out->n = s.n; out->len = s.len;
        memcpy(out->data, s.data, static_cast<size_t>(s.len));
        g_ring_tail = (g_ring_tail + 1) % kRingSlots;
        got = true;
    }
    __sync_lock_release(&g_ring_lock);
    return got;
}

void *msg_thread_main(void *)
{
    setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 10);
    static MsgSlot cur;
    mkdir(dg_dir(), 0755);
    {   // continue after an existing log (cap is per file)
        char p[200]; dpath(p, sizeof p, "msg.log");
        struct stat st;
        if (stat(p, &st) == 0) g_msg_bytes = static_cast<long>(st.st_size);
    }
    g_last_sum_ms = dg_up_ms();
    for (;;) {
        struct timespec ts; ts.tv_sec = 0; ts.tv_nsec = 100 * 1000000L;
        nanosleep(&ts, nullptr);
        mkdir(dg_dir(), 0755);                          // /data_persist may mount late; harmless when it exists
        while (ring_pop(&cur)) msg_process(cur);
        long now = dg_up_ms();
        if (now - g_last_sum_ms >= 30000) { g_last_sum_ms = now; msg_summary(now); }
    }
    return nullptr;
}

void start_msg_thread()
{
    if (g_msg_thread.exchange(1)) return;
    pthread_attr_t at; pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 128 * 1024);
    pthread_t th;
    if (pthread_create(&th, &at, msg_thread_main, nullptr) == 0) pthread_detach(th);
    else g_msg_thread.store(0);
    pthread_attr_destroy(&at);
}

void dg_atfork_child_jci()          // threads do not survive fork: restart them in the child
{
    g_fb_thread.store(0); g_msg_thread.store(0); g_ring_lock = 0;
    DB r; db_head(&r, "jciCARPLAY forked child, restarting fb + msg threads");
    db_emit(&r);
    start_fb_thread();
    start_msg_thread();
}

bool dg_cmdline_has(const char *needle)
{
    int fd = open("/proc/self/cmdline", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    char c[512]; ssize_t n = read(fd, c, sizeof c - 1);
    close(fd);
    if (n <= 0) return false;
    for (ssize_t i = 0; i < n; i++) if (c[i] == 0) c[i] = ' ';
    c[n] = 0;
    return strstr(c, needle) != nullptr;
}

} // namespace

__attribute__((constructor))
static void vmprobe_diag_init()
{
    bool me = dg_is_carplayd();
    bool jci = !me && dg_cmdline_has("jciCARPLAY");
#ifdef VMPROBE_HOSTTEST
    if (!me && getenv("VMPROBE_FORCE_JCI")) jci = true;       // host test only
#endif
    if (jci) {      // safe mode: passive msgrcv tap + fb sampler, NO signal handlers
        g_dg_jci = true;
        g_real_msgrcv = reinterpret_cast<msgrcv_fn_t>(dlsym(RTLD_NEXT, "msgrcv"));
        dg_loaded_note("ACTIVE (jciCARPLAY: msgrcv tap + fb sampler, no signal handlers)");
        start_msg_thread();
        start_fb_thread();
        pthread_atfork(nullptr, nullptr, dg_atfork_child_jci);
        return;
    }
    if (!me) { dg_loaded_note("inactive (not carplayd)"); return; }
    g_dg_ctor_pid = getpid();
    g_dg_armed = true;
    g_real_exit = reinterpret_cast<exit_fn_t>(dlsym(RTLD_NEXT, "exit"));
    g_real__exit = reinterpret_cast<exit_fn_t>(dlsym(RTLD_NEXT, "_exit"));
    g_real_Exit = reinterpret_cast<exit_fn_t>(dlsym(RTLD_NEXT, "_Exit"));
    dg_loaded_note("ACTIVE (carplayd, signal handlers installed)");
    install_dg_handlers();
    pthread_atfork(nullptr, nullptr, dg_atfork_child);
}

__attribute__((destructor))
static void vmprobe_diag_fini()
{
    if (!g_dg_armed) return;
    DB r; db_head(&r, "fini (destructor: normal exit() path)");
    db_emit(&r);
}

extern "C" VMP_EXPORT void vmp_exit_i(int c) __asm__("exit") __attribute__((noreturn));
extern "C" VMP_EXPORT void vmp_exit_i(int c)
{
    dg_note_exit_call("exit", c);
    if (g_real_exit) g_real_exit(c);
    for (;;) syscall(SYS_exit_group, c);
}
extern "C" VMP_EXPORT void vmp__exit_i(int c) __asm__("_exit") __attribute__((noreturn));
extern "C" VMP_EXPORT void vmp__exit_i(int c)
{
    dg_note_exit_call("_exit", c);
    if (g_real__exit) g_real__exit(c);
    for (;;) syscall(SYS_exit_group, c);
}
extern "C" VMP_EXPORT void vmp_Exit_i(int c) __asm__("_Exit") __attribute__((noreturn));
extern "C" VMP_EXPORT void vmp_Exit_i(int c)
{
    dg_note_exit_call("_Exit", c);
    if (g_real_Exit) g_real_Exit(c);
    for (;;) syscall(SYS_exit_group, c);
}

// Passive msgrcv interposer (jciCARPLAY only; elsewhere pure pass-through). Never changes data, return value or errno.
extern "C" VMP_EXPORT ssize_t vmp_msgrcv_i(int msqid, void *msgp, size_t msgsz, long msgtyp, int msgflg) __asm__("msgrcv");
extern "C" VMP_EXPORT ssize_t vmp_msgrcv_i(int msqid, void *msgp, size_t msgsz, long msgtyp, int msgflg)
{
    msgrcv_fn_t real = g_real_msgrcv;
    if (!real) {
        real = reinterpret_cast<msgrcv_fn_t>(dlsym(RTLD_NEXT, "msgrcv"));
        if (real == reinterpret_cast<msgrcv_fn_t>(&vmp_msgrcv_i)) real = nullptr;   // never recurse into ourselves
        g_real_msgrcv = real;
    }
    if (!real) {
#ifdef SYS_msgrcv
        return static_cast<ssize_t>(syscall(SYS_msgrcv, msqid, msgp, msgsz, msgtyp, msgflg));
#else
        errno = ENOSYS; return -1;
#endif
    }
    ssize_t n = real(msqid, msgp, msgsz, msgtyp, msgflg);
    if (g_dg_jci && n > 0 && !g_msg_stop.load()) {
        int saved = errno;
        if (!__sync_lock_test_and_set(&g_ring_lock, 1)) {
            int next = (g_ring_head + 1) % kRingSlots;
            if (next != g_ring_tail) {
                MsgSlot &s = g_ring[g_ring_head];
                size_t tot = sizeof(long) + static_cast<size_t>(n);
                if (tot > static_cast<size_t>(kSlotMax)) tot = kSlotMax;
                s.up_ms = dg_up_ms(); s.msqid = msqid; s.msgtyp = msgtyp; s.n = static_cast<long>(n); s.len = static_cast<int>(tot);
                memcpy(s.data, msgp, tot);
                g_ring_head = next;
            } else g_msg_drops.fetch_add(1);
            __sync_lock_release(&g_ring_lock);
        } else g_msg_drops.fetch_add(1);
        errno = saved;
    }
    return n;
}
