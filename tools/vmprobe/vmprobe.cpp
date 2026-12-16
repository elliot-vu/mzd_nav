// SPDX-License-Identifier: AGPL-3.0-or-later
//
// libvmprobe.so: STANDALONE discovery probe for the CarPlay video path (independent of the HUD mod).
// Loaded via LD_PRELOAD into /usr/bin/carplayd (GStreamer 0.10 + mfw_vpudec + v4lsink live there).
// Active ONLY when /proc/self/exe basename (or comm) == "carplayd"; every other process that inherits the
// preload only records one line in /tmp/vmprobe_loaded.log. No OCR, no splim engine, no libstdc++ needs.
//
// Everything about gst/glib is resolved with dlsym (no headers, no extra NEEDED). Interposers observe only:
// they call the real function, never block (log from streaming threads uses trylock), never hold refs on
// elements, and every buffer read is validated (size cap + mincore).
//
// Logs and dumps go to /data_persist/vmprobe/ (carplayd starts before /data_persist may be mounted, so the
// worker thread retries mkdir/open every 2 s for up to 180 s; every line is also written synchronously to /tmp/vmprobe.log).
// v4: carplayd daemonizes (fork + parent _exit): the constructor ONLY arms (one append to /tmp/vmprobe_loaded.log,
// pthread_atfork child note, dlsym of exit/_exit/_Exit). The probe (signal handlers + thread) starts lazily from the first
// gst interposer call, only in the forked child or >= 3 s after load. No persistent fds: every log line is open/write/close.
// exit/_exit/_Exit are interposed and logged to /tmp/vmprobe.log + /tmp/vmprobe_exit.log.
// v3: no dlopen interposer; hot-path hooks are pass-through unless /jci/vmprobe/hot_on exists; fatal-signal handler
// writes /tmp/vmprobe_crash.log (+ /data_persist/vmprobe/{crash.log,crashed}); "crashed"/"disabled" latch the probe off.
#include <atomic>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <ucontext.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define VMP_EXPORT __attribute__((visibility("default")))
#ifdef VMPROBE_DIAG
#include "vmprobe_diag.inc"
#else   // ---- full probe below; VMPROBE_DIAG build ends at the #endif at EOF
#define VMP_DIR "/data_persist/vmprobe"
#define VMP_LOG VMP_DIR "/probe.log"
#define VMP_TMPLOG "/tmp/vmprobe_loaded.log"
#define VMP_TMPLOG2 "/tmp/vmprobe.log"
#define VMP_CRASH_TMP "/tmp/vmprobe_crash.log"
#define VMP_EXITLOG "/tmp/vmprobe_exit.log"
#ifndef O_CLOEXEC
#define O_CLOEXEC 02000000
#endif

namespace {

bool g_armed = false;                   // constructor decided: this is carplayd and not latched
bool g_enabled = false;                 // probe really started (lazy, after daemonization) and not latched off
int  g_ctor_pid = 0;
long g_ctor_ms = 0;
std::atomic<int> g_started(0);
bool g_hot = false;                     // /jci/vmprobe/hot_on existed at load: data-path hooks may observe

// ---------------------------------------------------------------- clock (syscall: no -lrt)
long now_ms()
{
    struct timespec ts;
    if (syscall(SYS_clock_gettime, 1 /* CLOCK_MONOTONIC */, &ts) != 0) return 0;
    return static_cast<long>(ts.tv_sec) * 1000L + ts.tv_nsec / 1000000L;
}
void sleep_ms(int ms)
{
    struct timespec ts; ts.tv_sec = ms / 1000; ts.tv_nsec = (ms % 1000) * 1000000L;
    nanosleep(&ts, nullptr);
}

// ---------------------------------------------------------------- logging
// Every line is written SYNCHRONOUSLY (write(2), no stdio buffering) to /tmp/vmprobe.log (tmpfs, exists at boot,
// opened in the constructor, capped at 2 MB) so a crash/kill never loses it. Once /data_persist is mounted and
// /data_persist/vmprobe exists, the same lines are mirrored to probe.log there (the /tmp log is copied in first).
pthread_mutex_t g_lmu = PTHREAD_MUTEX_INITIALIZER;
bool g_tcap_noted = false;
bool g_gaveup = false;
bool g_dir_ok = false;                  // /data_persist/vmprobe usable
const long kTmpCap = 2L * 1024 * 1024;

// Async-signal-safe line builder + one-shot append (open/write/close, no persistent fd).
struct RB { char b[320]; int n; };
void rb_s(RB *r, const char *s) { while (*s && r->n < static_cast<int>(sizeof r->b) - 1) r->b[r->n++] = *s++; }
void rb_dec(RB *r, long v)
{
    char t[24]; int n = 0;
    unsigned long u = v < 0 ? 0ul - static_cast<unsigned long>(v) : static_cast<unsigned long>(v);
    do { t[n++] = static_cast<char>('0' + u % 10); u /= 10; } while (u && n < 22);
    if (v < 0) rb_s(r, "-");
    while (n && r->n < static_cast<int>(sizeof r->b) - 1) r->b[r->n++] = t[--n];
}
void raw_append(const char *path, const char *b, int n)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0) return;
    if (write(fd, b, n) < 0) { /* ignore */ }
    close(fd);
}

void vlog_impl(bool try_only, const char *fmt, va_list ap)
{
    char line[400];
    struct timeval tv; gettimeofday(&tv, nullptr);
    int n = snprintf(line, sizeof line, "%ld.%03ld ", static_cast<long>(tv.tv_sec), static_cast<long>(tv.tv_usec / 1000));
    int m = vsnprintf(line + n, sizeof line - n - 2, fmt, ap);
    if (m < 0) m = 0;
    n += m;
    if (n > static_cast<int>(sizeof line) - 2) n = sizeof line - 2;
    line[n++] = '\n'; line[n] = 0;
    if (try_only) { if (pthread_mutex_trylock(&g_lmu) != 0) return; }
    else pthread_mutex_lock(&g_lmu);
    int fd = open(VMP_TMPLOG2, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd >= 0) {
        struct stat st;
        if (fstat(fd, &st) == 0 && st.st_size + n > kTmpCap) {
            if (!g_tcap_noted) {
                g_tcap_noted = true;
                static const char msg[] = "vmprobe: /tmp/vmprobe.log reached 2 MB cap, no more lines here\n";
                if (write(fd, msg, sizeof msg - 1) < 0) { /* ignore */ }
            }
        } else if (write(fd, line, n) < 0) { /* ignore */ }
        close(fd);
    }
    if (g_dir_ok) {
        fd = open(VMP_LOG, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
        if (fd >= 0) {
            if (write(fd, line, n) < 0) { /* ignore */ }
            struct stat st;
            bool big = fstat(fd, &st) == 0 && st.st_size > 4 * 1024 * 1024;
            close(fd);
            if (big) rename(VMP_LOG, VMP_LOG ".1");
        }
    }
    pthread_mutex_unlock(&g_lmu);
}
void LOG(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void LOG(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vlog_impl(false, fmt, ap); va_end(ap); }
void LOGT(const char *fmt, ...) __attribute__((format(printf, 1, 2)));   // streaming threads: never blocks
void LOGT(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vlog_impl(true, fmt, ap); va_end(ap); }

// One line the first time an interposer is entered (pinpoints which hook runs before a crash).
#define FIRST_CALL(nm) do { static std::atomic<int> f_(0); if (g_enabled && !f_.exchange(1)) LOG("vmprobe: first call " nm); } while (0)

// /data_persist must be a real mount before we mkdir in it (otherwise we would write into the hidden rootfs dir).
bool data_persist_mounted()
{
    FILE *f = fopen("/proc/mounts", "r");
    if (!f) return false;
    char l[512]; bool ok = false;
    while (fgets(l, sizeof l, f)) {
        char *a = strchr(l, ' ');
        if (!a) continue;
        a++;
        char *b = strchr(a, ' ');
        if (!b) continue;
        *b = 0;
        if (!strcmp(a, "/data_persist")) { ok = true; break; }
    }
    fclose(f);
    return ok;
}

bool open_logdir(long elapsed_ms)
{
    if (!data_persist_mounted() && elapsed_ms < 120000) return false;
    if (mkdir(VMP_DIR, 0755) != 0 && errno != EEXIST) return false;
    int fd = open(VMP_LOG, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) == 0 && st.st_size == 0) {            // seed with everything logged so far
        int in = open(VMP_TMPLOG2, O_RDONLY | O_CLOEXEC);
        if (in >= 0) {
            char b[2048]; ssize_t r;
            while ((r = read(in, b, sizeof b)) > 0) if (write(fd, b, r) < 0) break;
            close(in);
        }
    }
    close(fd);
    pthread_mutex_lock(&g_lmu);
    g_dir_ok = true;
    pthread_mutex_unlock(&g_lmu);
    return true;
}

void tmp_note(const char *what)
{
    int fd = open(VMP_TMPLOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return;
    char exe[200] = "?", cm[48] = "?", line[480];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n > 0) exe[n] = 0;
    FILE *f = fopen("/proc/self/comm", "r");
    if (f) { if (fgets(cm, sizeof cm, f)) cm[strcspn(cm, "\r\n")] = 0; fclose(f); }
    int l = snprintf(line, sizeof line, "up_ms=%ld epoch=%ld pid=%d exe=%s comm=%s %s\n", now_ms(), static_cast<long>(time(nullptr)),
                     static_cast<int>(getpid()), exe, cm, what);
    if (l > 0 && write(fd, line, l) < 0) { /* ignore */ }
    close(fd);
}

// ---------------------------------------------------------------- resolved gst/glib symbols
struct Gst {
    int ok;                                       // 1 = GStreamer 0.10 API found
    void *(*object_ref)(void *);
    void  (*object_unref)(void *);
    void *(*mini_ref)(void *);
    void  (*mini_unref)(void *);
    void *(*get_static_pad)(void *, const char *);
    unsigned long (*add_buffer_probe)(void *, void *, void *);
    void  (*remove_buffer_probe)(void *, unsigned);
    void *(*neg_caps)(void *);
    char *(*caps_to_string)(void *);
    void  (*gfree)(void *);
    char *(*obj_name)(void *);                    // gst_object_get_name (g_strdup'd)
    void *(*obj_parent)(void *);                  // gst_object_get_parent (ref'd)
    void *(*bin_iter)(void *);
    int   (*iter_next)(void *, void *);
    void  (*iter_resync)(void *);
    void  (*iter_free)(void *);
    void *(*el_factory)(void *);
    const char *(*feat_name)(void *);
    int   (*check_inst)(void *, unsigned long);
    unsigned long (*bin_type)(void);
};
Gst g;
std::atomic<int> g_res_done(0);
pthread_mutex_t g_res_mu = PTHREAD_MUTEX_INITIALIZER;

template <class T> void sym(T &dst, const char *name) { dst = reinterpret_cast<T>(dlsym(RTLD_DEFAULT, name)); }

void resolve()
{
    if (g_res_done.load(std::memory_order_acquire)) return;
    pthread_mutex_lock(&g_res_mu);
    if (!g_res_done.load()) {
        sym(g.object_ref, "gst_object_ref");           sym(g.object_unref, "gst_object_unref");
        sym(g.mini_ref, "gst_mini_object_ref");        sym(g.mini_unref, "gst_mini_object_unref");
        sym(g.get_static_pad, "gst_element_get_static_pad");
        sym(g.add_buffer_probe, "gst_pad_add_buffer_probe");
        sym(g.remove_buffer_probe, "gst_pad_remove_buffer_probe");
        sym(g.neg_caps, "gst_pad_get_negotiated_caps");
        sym(g.caps_to_string, "gst_caps_to_string");   sym(g.gfree, "g_free");
        sym(g.obj_name, "gst_object_get_name");        sym(g.obj_parent, "gst_object_get_parent");
        sym(g.bin_iter, "gst_bin_iterate_recurse");    sym(g.iter_next, "gst_iterator_next");
        sym(g.iter_resync, "gst_iterator_resync");     sym(g.iter_free, "gst_iterator_free");
        sym(g.el_factory, "gst_element_get_factory");  sym(g.feat_name, "gst_plugin_feature_get_name");
        sym(g.check_inst, "g_type_check_instance_is_a"); sym(g.bin_type, "gst_bin_get_type");
        g.ok = (g.add_buffer_probe && g.get_static_pad && g.mini_ref && g.mini_unref) ? 1 : 0;
        g_res_done.store(1, std::memory_order_release);
    }
    pthread_mutex_unlock(&g_res_mu);
}

// Name of a gst object (copied, bounded). Never call with a dead object.
void obj_name_copy(void *o, char *out, size_t n)
{
    out[0] = 0;
    if (!o || !g.obj_name) return;
    char *s = g.obj_name(o);
    if (!s) return;
    snprintf(out, n, "%s", s);
    if (g.gfree) g.gfree(s);
}

// ---------------------------------------------------------------- validated buffer reads (GStreamer 0.10 GstBuffer, 32-bit)
const size_t kMaxFrameBytes = 8u * 1024 * 1024;
const size_t kInBytes = 64 * 1024;

bool page_range_mapped(const void *p, size_t len)
{
    long pg = sysconf(_SC_PAGESIZE);
    if (pg <= 0 || len == 0) return false;
    uintptr_t a = reinterpret_cast<uintptr_t>(p) & ~static_cast<uintptr_t>(pg - 1);
    size_t span = (reinterpret_cast<uintptr_t>(p) + len) - a;
    size_t n = (span + pg - 1) / pg;
    if (n > 4096) return false;
    unsigned char vec[4096];
    return mincore(reinterpret_cast<void *>(a), span, vec) == 0;
}

unsigned buf_size(const void *buf)      // GstBuffer.size (offset 20); caller guarantees plausible pointer
{
    if (!buf || (reinterpret_cast<uintptr_t>(buf) & 3)) return 0;
    return *reinterpret_cast<const unsigned *>(static_cast<const uint8_t *>(buf) + 20);
}
bool buf_view(const void *buf, const uint8_t **data, size_t *size)
{
    *data = nullptr; *size = 0;
    if (!buf || (reinterpret_cast<uintptr_t>(buf) & 3)) return false;
    const uint8_t *b = static_cast<const uint8_t *>(buf);
    const uint8_t *d = *reinterpret_cast<uint8_t *const *>(b + 16);
    size_t sz = *reinterpret_cast<const unsigned *>(b + 20);
    if (!d || sz == 0 || sz > kMaxFrameBytes || !page_range_mapped(d, sz)) return false;
    *data = d; *size = sz;
    return true;
}

// ---------------------------------------------------------------- pad probes (frame counters, dumps, H.264 input head)
const int kMaxPP = 48;
struct PP {
    std::atomic<int> used;
    bool in, dec;
    void *pad; unsigned long id;
    int idx;
    char name[32]; char caps[240];
    std::atomic<unsigned> frames, last_size, kb;
    std::atomic<long> last_ms;
    std::atomic<int> want_save;
    unsigned saved_n, stat_frames;
    uint8_t *inbuf;                        // first 64 KB of the input (dec sink pad only)
    std::atomic<unsigned> infill;
    int in_written;
    long born_ms;
};
PP g_pp[kMaxPP];
pthread_mutex_t g_el_mu = PTHREAD_MUTEX_INITIALIZER;
std::atomic<int>    g_pjob(0);             // 0 idle, 2 filling, 1 ready
std::atomic<void *> g_pjob_buf(nullptr);
std::atomic<int>    g_pjob_idx(0);

void pp_hit(PP *p, void *buf)
{
    if (!p || !buf) return;
    p->frames.fetch_add(1, std::memory_order_relaxed);
    unsigned sz = buf_size(buf);
    p->last_size.store(sz, std::memory_order_relaxed);
    p->kb.fetch_add(sz / 1024, std::memory_order_relaxed);
    p->last_ms.store(now_ms(), std::memory_order_relaxed);
    if (p->inbuf) {
        unsigned fill = p->infill.load(std::memory_order_relaxed);
        if (fill < kInBytes) {
            const uint8_t *d; size_t s;
            if (buf_view(buf, &d, &s)) {
                size_t n = s; if (n > kInBytes - fill) n = kInBytes - fill;
                memcpy(p->inbuf + fill, d, n);
                p->infill.store(fill + static_cast<unsigned>(n), std::memory_order_relaxed);
            }
        }
    }
    if (!p->want_save.load(std::memory_order_relaxed)) return;
    int e = 0;
    if (!g_pjob.compare_exchange_strong(e, 2)) return;
    void *r = g.mini_ref(buf);
    if (!r) { g_pjob.store(0); return; }
    p->want_save.store(0);
    g_pjob_idx.store(p->idx);
    g_pjob_buf.store(r, std::memory_order_release);
    g_pjob.store(1, std::memory_order_release);
}
int pp_cb_010(void *, void *buf, void *ud) { pp_hit(static_cast<PP *>(ud), buf); return 1; }   // TRUE: keep buffer

// g_el_mu held. role: 0 dec (src out + sink in), 1 src pad out, 2 sink pad in.
void pp_attach_pad(void *el, const char *pname, bool in, bool dec, const char *nm)
{
    int slot = -1;
    for (int i = 0; i < kMaxPP; i++) if (!g_pp[i].used.load()) { slot = i; break; }
    if (slot < 0) { LOG("vmprobe: pp slots full, no probe for %s.%s", nm, pname); return; }
    void *pad = g.get_static_pad(el, pname);
    if (!pad) return;
    PP &p = g_pp[slot];
    p.in = in; p.dec = dec; p.pad = pad; p.idx = slot; p.caps[0] = 0;
    p.frames.store(0); p.last_size.store(0); p.kb.store(0); p.last_ms.store(0); p.want_save.store(0);
    p.saved_n = 0; p.stat_frames = 0; p.infill.store(0); p.in_written = 0; p.born_ms = now_ms();
    p.inbuf = (dec && in) ? static_cast<uint8_t *>(malloc(kInBytes)) : nullptr;
    snprintf(p.name, sizeof p.name, "%s", nm);
    for (char *c = p.name; *c; c++)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '_' || *c == '-')) *c = '_';
    unsigned long id = g.add_buffer_probe(pad, reinterpret_cast<void *>(pp_cb_010), &p);
    if (!id) {
        if (g.object_unref) g.object_unref(pad);
        free(p.inbuf); p.inbuf = nullptr;
        return;
    }
    p.id = id;
    p.used.store(1);
    LOG("vmprobe: probe slot %d on %s.%s (%s%s)", slot, nm, pname, in ? "in" : "out", dec ? ", decoder" : "");
}

const char *const kDecPats[]  = { "vpudec", "h264dec", "avdec_h264", "ffdec_h264", "imxvpudec", nullptr };
const char *const kSrcPats[]  = { "parse", "appsrc", "typefind", "demux", nullptr };      // probe the src pad
const char *const kSnkPats[]  = { "sink", "colorspace", "capsfilter", nullptr };            // probe the sink pad
bool has_any(const char *name, const char *const *pats)
{
    for (int i = 0; pats[i]; i++) if (strstr(name, pats[i])) return true;
    return false;
}

// ---------------------------------------------------------------- element registry (pointers only, NO refs held)
const int kSeen = 512;
void *g_seen_el[kSeen];
int   g_seen_n = 0;
std::atomic<int> g_nmake(0), g_nbin(0), g_npipe(0);

bool seen_check_add(void *el)           // true if already known
{
    pthread_mutex_lock(&g_el_mu);
    for (int i = 0; i < g_seen_n; i++) if (g_seen_el[i] == el) { pthread_mutex_unlock(&g_el_mu); return true; }
    if (g_seen_n < kSeen) g_seen_el[g_seen_n++] = el;
    else g_seen_el[g_nmake.load() % kSeen] = el;
    pthread_mutex_unlock(&g_el_mu);
    return false;
}
void seen_force_add(void *el)           // make() always wins: pointer may be a reused address
{
    pthread_mutex_lock(&g_el_mu);
    int i;
    for (i = 0; i < g_seen_n; i++) if (g_seen_el[i] == el) break;
    if (i == g_seen_n) { if (g_seen_n < kSeen) g_seen_el[g_seen_n++] = el; else g_seen_el[g_nmake.load() % kSeen] = el; }
    pthread_mutex_unlock(&g_el_mu);
}

// parent: may be null. Logs and (for video-path elements) attaches probes.
void note_element(void *el, const char *fname, const char *name, void *parent, const char *pname, const char *tag)
{
    if (!el || !fname) return;
    LOG("vmprobe: %s factory=%s name=%s el=%p parent=%p(%s)", tag, fname, name ? name : "?", el, parent, pname ? pname : "");
    resolve();
    if (!g.ok) return;
    bool dec = has_any(fname, kDecPats);
    bool src = !dec && has_any(fname, kSrcPats);
    bool snk = !dec && !src && has_any(fname, kSnkPats);
    if (!dec && !src && !snk) return;
    pthread_mutex_lock(&g_el_mu);
    if (dec) { pp_attach_pad(el, "src", false, true, fname); pp_attach_pad(el, "sink", true, true, fname); }
    else if (src) pp_attach_pad(el, "src", false, false, fname);
    else pp_attach_pad(el, "sink", true, false, fname);
    pthread_mutex_unlock(&g_el_mu);
}

void after_make(void *el, const char *fname, const char *name)
{
    if (!g_enabled || !el || !fname) return;
    if (g_nmake.fetch_add(1) >= 3000) return;
    seen_force_add(el);
    note_element(el, fname, name, nullptr, "", "make");
}

void log_pipeline(const char *desc)
{
    int n = ++g_npipe;
    if (desc && n <= 300) LOG("vmprobe: gst_parse_launch #%d: %.1500s", n, desc);
}

// Walk a bin recursively and log/probe every element not yet known (parent chain via gst_object_get_parent).
void scan_bin(void *top, const char *tag)
{
    if (!top) return;
    resolve();
    if (!g.ok || !g.el_factory || !g.feat_name || !g.bin_iter || !g.iter_next || !g.iter_free) return;
    bool is_bin = g.check_inst && g.bin_type && g.check_inst(top, g.bin_type());
    char tn[64]; obj_name_copy(top, tn, sizeof tn);
    LOG("vmprobe: %s top=%p name=%s is_bin=%d", tag, top, tn, is_bin ? 1 : 0);
    if (!is_bin) return;
    void *it = g.bin_iter(top);
    if (!it) return;
    int resyncs = 0, count = 0;
    for (;;) {
        void *el = nullptr;
        int r = g.iter_next(it, &el);                    // 0.10: el returned with a ref
        if (r == 1) {
            if (el && ++count < 512) {
                void *f = g.el_factory(el);
                const char *fn = f ? g.feat_name(f) : nullptr;
                char nm[64], pn[64] = "";
                obj_name_copy(el, nm, sizeof nm);
                void *par = g.obj_parent ? g.obj_parent(el) : nullptr;   // ref'd
                if (par) { obj_name_copy(par, pn, sizeof pn); if (g.object_unref) g.object_unref(par); }
                bool known = seen_check_add(el);
                if (!known) note_element(el, fn ? fn : "(bin)", nm, par, pn, "elem");
            }
            if (el && g.object_unref) g.object_unref(el);
        } else if (r == 2 && g.iter_resync && resyncs++ < 3) {
            g.iter_resync(it);
        } else break;
    }
    g.iter_free(it);
}

// ---------------------------------------------------------------- data-path hooks: pad_push / appsrc push / appsink pull
const int kHT = 128;
struct HE {
    std::atomic<void *> key;
    int kind;                                // 0 pad_push, 1 appsrc_push, 2 appsink_pull
    std::atomic<unsigned> calls, last_size, kb;
    std::atomic<long> last_log_ms;
    char name[64];
};
HE g_ht[kHT];
const char *const kKind[] = { "pad_push", "appsrc_push", "appsink_pull" };

HE *ht_get(void *key, int kind)
{
    uintptr_t h = (reinterpret_cast<uintptr_t>(key) >> 4) * 2654435761u;
    for (int i = 0; i < kHT; i++) {
        HE &e = g_ht[(h + i) % kHT];
        void *k = e.key.load(std::memory_order_acquire);
        if (k == key && e.kind == kind) return &e;
        if (!k) {
            void *exp = nullptr;
            if (e.key.compare_exchange_strong(exp, key)) { e.kind = kind; return &e; }
            if (e.key.load() == key && e.kind == kind) return &e;
        }
    }
    return nullptr;
}

// Log first 20 calls, then 1 per 30 s per element. Streaming-thread safe (trylock logging).
void hook_note(void *obj, int kind, void *buf, bool is_pad)
{
    HE *e = ht_get(obj, kind);
    if (!e) return;
    unsigned sz = buf_size(buf);
    unsigned n = e->calls.fetch_add(1, std::memory_order_relaxed) + 1;
    e->last_size.store(sz, std::memory_order_relaxed);
    e->kb.fetch_add(sz / 1024, std::memory_order_relaxed);
    long now = now_ms();
    bool doit = n <= 20;
    if (!doit) {
        long last = e->last_log_ms.load(std::memory_order_relaxed);
        if (now - last >= 30000 && e->last_log_ms.compare_exchange_strong(last, now)) doit = true;
    } else e->last_log_ms.store(now, std::memory_order_relaxed);
    if (!doit) return;
    if (n == 1 && g.obj_name) {
        char nm[48]; obj_name_copy(obj, nm, sizeof nm);
        char pn[40] = "";
        if (is_pad && g.obj_parent) {
            void *par = g.obj_parent(obj);
            if (par) { obj_name_copy(par, pn, sizeof pn); if (g.object_unref) g.object_unref(par); }
        }
        snprintf(e->name, sizeof e->name, "%s%s%s", pn, pn[0] ? "." : "", nm);
    }
    LOGT("vmprobe: %s %p(%s) call#%u size=%u", kKind[kind], obj, e->name, n, sz);
}

// ---------------------------------------------------------------- probe worker
const int kProbeFiles = 24;
const unsigned long long kMinFreeBytes = 60ull * 1024 * 1024;
char g_pring[kProbeFiles][128];
int  g_pring_n = 0;

bool probe_space_ok()
{
    struct statvfs sv;
    if (statvfs(VMP_DIR, &sv) != 0) return false;
    return static_cast<unsigned long long>(sv.f_bavail) * sv.f_frsize >= kMinFreeBytes;
}
void unlink_with_meta(const char *path)
{
    unlink(path);
    char m[140]; snprintf(m, sizeof m, "%s.meta", path); unlink(m);
}
void pring_add(const char *path)         // evicts the oldest dump once 24 files exist
{
    for (int i = 0; i < kProbeFiles; i++) if (!strcmp(g_pring[i], path)) return;
    if (g_pring[g_pring_n][0]) unlink_with_meta(g_pring[g_pring_n]);
    snprintf(g_pring[g_pring_n], sizeof g_pring[0], "%s", path);
    g_pring_n = (g_pring_n + 1) % kProbeFiles;
}
void pring_load()
{
    DIR *d = opendir(VMP_DIR);
    if (!d) return;
    struct dirent *e;
    int n = 0;
    while ((e = readdir(d)) != nullptr && n < kProbeFiles) {
        size_t l = strlen(e->d_name);
        if (l > 4 && (!strcmp(e->d_name + l - 4, ".raw") || !strcmp(e->d_name + l - 4, ".bin")))
            snprintf(g_pring[n++], sizeof g_pring[0], VMP_DIR "/%.90s", e->d_name);
    }
    closedir(d);
    g_pring_n = n % kProbeFiles;
}

char *caps_str_of(void *pad)             // malloc'd copy or nullptr
{
    if (!pad || !g.neg_caps) return nullptr;
    void *caps = g.neg_caps(pad);
    if (!caps) return nullptr;
    char *out = nullptr;
    char *s = g.caps_to_string ? g.caps_to_string(caps) : nullptr;
    if (s) { out = strdup(s); if (g.gfree) g.gfree(s); }
    if (g.mini_unref) g.mini_unref(caps);
    return out;
}

void probe_snapshot(int secs)
{
    char path[96];
    snprintf(path, sizeof path, VMP_DIR "/maps_%d.txt", secs);
    FILE *o = fopen(path, "w");
    if (!o) return;
    char buf[400];
    ssize_t rl = readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (rl > 0) { buf[rl] = 0; fprintf(o, "# exe\n%s\n", buf); }
    fprintf(o, "# pid %d after %d s\n# libs\n", static_cast<int>(getpid()), secs);
    static char seen[300][128];
    int ns = 0;
    FILE *m = fopen("/proc/self/maps", "r");
    if (m) {
        while (fgets(buf, sizeof buf, m)) {
            char *sl = strchr(buf, '/');
            if (!sl) continue;
            sl[strcspn(sl, "\r\n")] = 0;
            int i; for (i = 0; i < ns; i++) if (!strcmp(seen[i], sl)) break;
            if (i == ns && ns < 300) { snprintf(seen[ns++], sizeof seen[0], "%s", sl); fprintf(o, "%s\n", sl); }
        }
        fclose(m);
    }
    fprintf(o, "# threads\n");
    DIR *d = opendir("/proc/self/task");
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != nullptr) {
            if (e->d_name[0] == '.') continue;
            char cp[64], nm[64] = "?";
            snprintf(cp, sizeof cp, "/proc/self/task/%.20s/comm", e->d_name);
            FILE *c = fopen(cp, "r");
            if (c) { if (fgets(nm, sizeof nm, c)) nm[strcspn(nm, "\r\n")] = 0; fclose(c); }
            fprintf(o, "%s %s\n", e->d_name, nm);
        }
        closedir(d);
    }
    fprintf(o, "# fds\n");
    d = opendir("/proc/self/fd");
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != nullptr) {
            if (e->d_name[0] == '.') continue;
            char fp[64], tgt[200];
            snprintf(fp, sizeof fp, "/proc/self/fd/%.20s", e->d_name);
            ssize_t n = readlink(fp, tgt, sizeof tgt - 1);
            if (n > 0) { tgt[n] = 0; fprintf(o, "%s -> %s\n", e->d_name, tgt); }
        }
        closedir(d);
    }
    fprintf(o, "# maps\n");
    m = fopen("/proc/self/maps", "r");
    if (m) { while (fgets(buf, sizeof buf, m)) fputs(buf, o); fclose(m); }
    fclose(o);
    LOG("vmprobe: snapshot %s", path);
}

void probe_process_job()
{
    void *buf = g_pjob_buf.exchange(nullptr);
    if (!buf) { g_pjob.store(0); return; }
    int idx = g_pjob_idx.load();
    if (idx >= 0 && idx < kMaxPP && g_pp[idx].used.load() && probe_space_ok()) {
        PP &p = g_pp[idx];
        char *cs = nullptr;
        pthread_mutex_lock(&g_el_mu);
        cs = caps_str_of(p.pad);
        pthread_mutex_unlock(&g_el_mu);
        const uint8_t *data; size_t size;
        if (buf_view(buf, &data, &size)) {
            char path[128], mpath[140];
            snprintf(path, sizeof path, VMP_DIR "/%s-%d_%u.raw", p.name, idx, p.saved_n % 4);
            FILE *o = fopen(path, "wb");
            if (o) {
                size_t w = fwrite(data, 1, size, o);
                fclose(o);
                snprintf(mpath, sizeof mpath, "%s.meta", path);
                FILE *mf = fopen(mpath, "w");
                if (mf) {
                    fprintf(mf, "element=%s slot=%d bytes=%zu written=%zu uptime_ms=%ld\ncaps=%s\n", p.name, idx, size, w,
                            now_ms(), cs ? cs : "(none)");
                    fclose(mf);
                }
                pring_add(path);
                p.saved_n++;
                LOG("vmprobe: frame %s bytes=%zu caps=%.300s", path, size, cs ? cs : "(none)");
            }
        } else {
            LOG("vmprobe: frame from %s not readable", p.name);
        }
        free(cs);
    }
    if (g.mini_unref) g.mini_unref(buf);
    g_pjob.store(0, std::memory_order_release);
}

void probe_poll_caps()
{
    pthread_mutex_lock(&g_el_mu);
    for (int i = 0; i < kMaxPP; i++) {
        PP &p = g_pp[i];
        if (!p.used.load()) continue;
        char *s = caps_str_of(p.pad);
        if (s && strncmp(p.caps, s, sizeof p.caps - 1) != 0) {
            snprintf(p.caps, sizeof p.caps, "%s", s);
            LOG("vmprobe: caps %s.%s: %.500s", p.name, p.in ? "in" : "out", s);
        }
        free(s);
    }
    pthread_mutex_unlock(&g_el_mu);
}

void probe_save_inputs(long now)
{
    for (int i = 0; i < kMaxPP; i++) {
        PP &p = g_pp[i];
        if (!p.used.load() || !p.inbuf || p.in_written) continue;
        unsigned fill = p.infill.load();
        if (fill == 0 || (fill < kInBytes && now - p.born_ms < 90000)) continue;
        p.in_written = 1;
        if (!probe_space_ok()) continue;
        char path[128];
        snprintf(path, sizeof path, VMP_DIR "/%s-%d_in.bin", p.name, i);
        FILE *o = fopen(path, "wb");
        if (!o) continue;
        fwrite(p.inbuf, 1, fill, o); fclose(o);
        pring_add(path);
        LOG("vmprobe: input head %s bytes=%u (first %u of stream)", path, fill, fill);
    }
}

void probe_stats(long period_ms)
{
    pthread_mutex_lock(&g_el_mu);
    int live = 0;
    for (int i = 0; i < kMaxPP; i++) {
        PP &p = g_pp[i];
        if (!p.used.load()) continue;
        live++;
        unsigned fr = p.frames.load();
        double fps = (fr - p.stat_frames) * 1000.0 / static_cast<double>(period_ms);
        p.stat_frames = fr;
        LOG("vmprobe: stat %s.%s slot=%d frames=%u fps=%.2f last_size=%u total_kb=%u", p.name, p.in ? "in" : "out", i, fr, fps,
            p.last_size.load(), p.kb.load());
    }
    pthread_mutex_unlock(&g_el_mu);
    LOG("vmprobe: stat probes=%d makes=%d", live, g_nmake.load());
    for (int i = 0; i < kHT; i++) {
        HE &e = g_ht[i];
        void *k = e.key.load();
        if (!k) continue;
        LOG("vmprobe: stat %s %p(%s) calls=%u last_size=%u total_kb=%u", kKind[e.kind], k, e.name, e.calls.load(), e.last_size.load(),
            e.kb.load());
    }
}

// ---------------------------------------------------------------- fatal signal handler (async-signal-safe only)
const int kSigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
const int kNSig = 5;
struct sigaction g_old[kNSig];
bool g_handlers = false;
std::atomic<int> g_in_crash(0);
char g_altstack[32768];
char g_altstack2[32768];
char g_co[4096];
int  g_con = 0;

void co_s(const char *s) { while (*s && g_con < static_cast<int>(sizeof g_co) - 1) g_co[g_con++] = *s++; }
void co_hex(unsigned long v)
{
    static const char hx[] = "0123456789abcdef";
    char t[2 + sizeof(long) * 2 + 1];
    int n = 0;
    t[n++] = '0'; t[n++] = 'x';
    for (int i = static_cast<int>(sizeof(long)) * 8 - 4; i >= 0; i -= 4) t[n++] = hx[(v >> i) & 0xf];
    t[n] = 0;
    co_s(t);
}
void co_dec(long v)
{
    char t[24]; int n = 0;
    unsigned long u = v < 0 ? 0ul - static_cast<unsigned long>(v) : static_cast<unsigned long>(v);
    do { t[n++] = static_cast<char>('0' + u % 10); u /= 10; } while (u && n < 22);
    if (v < 0) co_s("-");
    char o[24]; int k = 0;
    while (n) o[k++] = t[--n];
    o[k] = 0;
    co_s(o);
}
void co_write_to(const char *path, bool marker_only)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0) return;
    if (!marker_only) { if (write(fd, g_co, g_con) < 0) { /* ignore */ } }
    else if (write(fd, "1\n", 2) < 0) { /* ignore */ }
    close(fd);
}

struct MapRes {
    unsigned long addr;
    bool found, rd;
    unsigned long off, rstart, rend;
    char mod[100];
};
unsigned long mp_hex(const char **pp)
{
    unsigned long v = 0; const char *p = *pp;
    for (;; p++) {
        char c = *p; int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else break;
        v = (v << 4) | static_cast<unsigned long>(d);
    }
    *pp = p;
    return v;
}
void mp_line(char *l, MapRes *r, int n)
{
    const char *p = l;
    unsigned long s = mp_hex(&p);
    if (*p != '-') return;
    p++;
    unsigned long e = mp_hex(&p);
    if (*p != ' ') return;
    p++;
    const char *perms = p;
    if (!perms[0] || !perms[1] || !perms[2] || !perms[3]) return;
    p += 4;
    while (*p == ' ') p++;
    unsigned long off = mp_hex(&p);
    while (*p == ' ') p++;
    while (*p && *p != ' ') p++;                 // dev
    while (*p == ' ') p++;
    while (*p && *p != ' ') p++;                 // inode
    while (*p == ' ') p++;
    for (int i = 0; i < n; i++) {
        if (r[i].found || r[i].addr < s || r[i].addr >= e) continue;
        r[i].found = true; r[i].rd = perms[0] == 'r';
        r[i].off = r[i].addr - s + off; r[i].rstart = s; r[i].rend = e;
        int k = 0;
        while (p[k] && k < static_cast<int>(sizeof r[i].mod) - 1) { r[i].mod[k] = p[k]; k++; }
        r[i].mod[k] = 0;
    }
}
void maps_lookup(MapRes *r, int n)
{
    int fd = open("/proc/self/maps", O_RDONLY);
    if (fd < 0) return;
    static char buf[16384 + 512];
    int have = 0;
    for (;;) {
        ssize_t k = read(fd, buf + have, 16384);
        if (k <= 0) break;
        have += static_cast<int>(k);
        int ls = 0;
        for (int i = 0; i < have; i++)
            if (buf[i] == '\n') { buf[i] = 0; mp_line(buf + ls, r, n); ls = i + 1; }
        int rem = have - ls;
        if (rem > 0 && rem <= 512) { memmove(buf, buf + ls, rem); have = rem; } else have = 0;
    }
    close(fd);
}

void restore_handlers()
{
    if (!g_handlers) return;
    g_handlers = false;
    for (int i = 0; i < kNSig; i++) sigaction(kSigs[i], &g_old[i], nullptr);
}
void restore_one(int sig)
{
    for (int i = 0; i < kNSig; i++)
        if (kSigs[i] == sig) { sigaction(sig, &g_old[i], nullptr); return; }
    signal(sig, SIG_DFL);
}

void co_mod(const char *label, MapRes *r)
{
    co_s(label); co_hex(r->addr);
    if (r->found) { co_s(" = "); co_s(r->mod[0] ? r->mod : "[anon]"); co_s(" + "); co_hex(r->off); }
    else co_s(" = (unmapped)");
    co_s("\n");
}

void crash_handler(int sig, siginfo_t *si, void *ucv)
{
    if (g_in_crash.exchange(1)) { restore_one(sig); return; }
    g_con = 0;
    unsigned long pc = 0, lr = 0, sp = 0, rr[4] = { 0, 0, 0, 0 };
    ucontext_t *uc = static_cast<ucontext_t *>(ucv);
    if (uc) {
#if defined(__linux__) && defined(__arm__)
        pc = uc->uc_mcontext.arm_pc; lr = uc->uc_mcontext.arm_lr; sp = uc->uc_mcontext.arm_sp;
        rr[0] = uc->uc_mcontext.arm_r0; rr[1] = uc->uc_mcontext.arm_r1; rr[2] = uc->uc_mcontext.arm_r2; rr[3] = uc->uc_mcontext.arm_r3;
#elif defined(__linux__) && defined(__aarch64__)
        pc = uc->uc_mcontext.pc; lr = uc->uc_mcontext.regs[30]; sp = uc->uc_mcontext.sp;
        for (int i = 0; i < 4; i++) rr[i] = uc->uc_mcontext.regs[i];
#elif defined(__linux__) && defined(__x86_64__)
        pc = uc->uc_mcontext.gregs[REG_RIP]; sp = uc->uc_mcontext.gregs[REG_RSP];
        rr[0] = uc->uc_mcontext.gregs[REG_RDI]; rr[1] = uc->uc_mcontext.gregs[REG_RSI];
        rr[2] = uc->uc_mcontext.gregs[REG_RDX]; rr[3] = uc->uc_mcontext.gregs[REG_RCX];
#endif
    }
    const char *nm = sig == SIGSEGV ? "SIGSEGV" : sig == SIGBUS ? "SIGBUS" : sig == SIGILL ? "SIGILL" :
                     sig == SIGFPE ? "SIGFPE" : sig == SIGABRT ? "SIGABRT" : "SIG?";
    co_s("=== vmprobe FATAL ");
    co_s(nm); co_s(" signo="); co_dec(sig);
    co_s(" si_code="); co_dec(si ? si->si_code : 0);
    co_s(" si_addr="); co_hex(si ? reinterpret_cast<unsigned long>(si->si_addr) : 0);
    co_s(" pid="); co_dec(getpid());
    co_s(" tid="); co_dec(syscall(SYS_gettid));
    co_s(" uptime_ms="); co_dec(now_ms());
    co_s("\n");
    MapRes mr[3];
    memset(mr, 0, sizeof mr);
    mr[0].addr = pc; mr[1].addr = lr; mr[2].addr = sp;
    maps_lookup(mr, 3);
    co_mod("pc=", &mr[0]);
    co_mod("lr=", &mr[1]);
    co_s("sp="); co_hex(sp); co_s(" r0="); co_hex(rr[0]); co_s(" r1="); co_hex(rr[1]);
    co_s(" r2="); co_hex(rr[2]); co_s(" r3="); co_hex(rr[3]); co_s("\n");
    if (mr[2].found && mr[2].rd && !(sp & (sizeof(long) - 1))) {
        unsigned long avail = (mr[2].rend - sp) / sizeof(long);
        if (avail > 24) avail = 24;
        const unsigned long *w = reinterpret_cast<const unsigned long *>(sp);
        co_s("stack:");
        for (unsigned long i = 0; i < avail; i++) { co_s(" "); co_hex(w[i]); }
        co_s("\n");
    }
    // Destinations: /tmp log, /tmp crash file, persistent copy + latch file (if the dir already exists).
    co_write_to(VMP_TMPLOG2, false);
    co_write_to(VMP_CRASH_TMP, false);
    co_write_to(VMP_DIR "/crash.log", false);
    co_write_to(VMP_DIR "/crashed", true);
    restore_one(sig);
    if (sig == SIGABRT || !si || si->si_code <= 0) raise(sig);
    // fault signals: returning re-executes the faulting instruction under the restored handler / SIG_DFL
}

void install_handlers()
{
    stack_t ss;
    memset(&ss, 0, sizeof ss);
    ss.ss_sp = g_altstack; ss.ss_size = sizeof g_altstack; ss.ss_flags = 0;
    sigaltstack(&ss, nullptr);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = crash_handler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    for (int i = 0; i < kNSig; i++) sigaction(kSigs[i], &sa, &g_old[i]);
    g_handlers = true;
}

std::atomic<int> g_exit_noted(0);
void note_exit()
{
    if (!g_enabled || g_exit_noted.exchange(1)) return;
    LOG("vmprobe: carplayd exiting normally (pid %d)", static_cast<int>(getpid()));
}
extern "C" void vmp_atexit_cb() { note_exit(); }

bool latched()
{
    return access(VMP_DIR "/disabled", F_OK) == 0 || access(VMP_DIR "/crashed", F_OK) == 0;
}

// ---------------------------------------------------------------- probe worker thread
void *probe_main(void *)
{
    setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 10);
    {
        stack_t ss;
        memset(&ss, 0, sizeof ss);
        ss.ss_sp = g_altstack2; ss.ss_size = sizeof g_altstack2;
        sigaltstack(&ss, nullptr);
    }
    long t0 = now_ms();
    LOG("vmprobe: thread started (work starts after 20 s)");
    long t_work = t0 + 20000, next_dir = t0, next_hb = t0 + 10000;
    bool dir_try = true, inited = false;
    long next_caps = 0, next_save = 0, next_stat = 0;
    long snap[3] = { 0, 0, 0 };
    bool snapd[3] = { false, false, false };
    for (;;) {
        sleep_ms(200);
        long now = now_ms();
        if (dir_try && now >= next_dir) {
            next_dir = now + 2000;
            if (data_persist_mounted() && latched()) {
                LOG("vmprobe: latch file found in " VMP_DIR " (crashed/disabled): probe going inactive");
                restore_handlers();
                g_enabled = false;
                tmp_note("latched off by /data_persist/vmprobe/{crashed,disabled}");
                return nullptr;
            }
            if (open_logdir(now - t0)) {
                dir_try = false;
                pring_load();
                LOG("vmprobe: log dir ready after %ld ms (ring=%d files)", now - t0, g_pring_n);
            } else if (now - t0 >= 180000) {
                dir_try = false;
                pthread_mutex_lock(&g_lmu); g_gaveup = true; pthread_mutex_unlock(&g_lmu);
                tmp_note("gave up: /data_persist/vmprobe unavailable after 180 s");
                LOG("vmprobe: gave up on /data_persist/vmprobe (only /tmp/vmprobe.log)");
            }
        }
        if (now >= next_hb) {
            next_hb = now + 10000;
            unsigned fr = 0, hot = 0;
            for (int i = 0; i < kMaxPP; i++) if (g_pp[i].used.load()) fr += g_pp[i].frames.load();
            for (int i = 0; i < kHT; i++) if (g_ht[i].key.load()) hot += g_ht[i].calls.load();
            struct sigaction cur;
            memset(&cur, 0, sizeof cur);
            int segv_ours = (sigaction(SIGSEGV, nullptr, &cur) == 0 && (cur.sa_flags & SA_SIGINFO) && cur.sa_sigaction == crash_handler) ? 1 : 0;
            LOG("vmprobe: heartbeat up=%lds pid=%d ppid=%d frames=%u hot_calls=%u makes=%d bins=%d dir=%d hot=%d segv_ours=%d", now / 1000,
                static_cast<int>(getpid()), static_cast<int>(getppid()), fr, hot, g_nmake.load(), g_nbin.load(), g_dir_ok ? 1 : 0,
                g_hot ? 1 : 0, segv_ours);
        }
        if (g_pjob.load(std::memory_order_acquire) == 1) probe_process_job();
        if (now < t_work) continue;
        if (!inited) {
            inited = true;
            resolve();
            next_caps = now; next_save = now + 20000; next_stat = now + 30000;
            snap[0] = now + 40000; snap[1] = now + 160000; snap[2] = now + 280000;
            LOG("vmprobe: work phase started (gst api=%d)", g.ok);
        }
        if (now >= next_caps) { next_caps = now + 2000; probe_poll_caps(); if (g_dir_ok) probe_save_inputs(now); }
        if (now >= next_save) {
            next_save = now + 20000;
            pthread_mutex_lock(&g_el_mu);
            for (int i = 0; i < kMaxPP; i++)
                if (g_pp[i].used.load() && g_pp[i].dec && !g_pp[i].in) g_pp[i].want_save.store(1);
            pthread_mutex_unlock(&g_el_mu);
        }
        if (now >= next_stat) { next_stat = now + 30000; probe_stats(30000); }
        for (int sI = 0; sI < 3; sI++)
            if (!snapd[sI] && now >= snap[sI]) {
                snapd[sI] = true;
                if (g_dir_ok) probe_snapshot(static_cast<int>((now - t0) / 1000));
            }
    }
    return nullptr;
}

bool is_carplayd()
{
    char b[256];
    ssize_t n = readlink("/proc/self/exe", b, sizeof b - 1);
    if (n > 0) {
        b[n] = 0;
        const char *base = strrchr(b, '/'); base = base ? base + 1 : b;
        if (!strcmp(base, "carplayd")) return true;
    }
    FILE *f = fopen("/proc/self/comm", "r");
    if (f) {
        char c[64] = "";
        if (fgets(c, sizeof c, f)) c[strcspn(c, "\r\n")] = 0;
        fclose(f);
        if (!strcmp(c, "carplayd")) return true;
    }
    return false;
}

typedef void (*exit_fn_t)(int);
exit_fn_t g_real_exit = nullptr, g_real__exit = nullptr, g_real_Exit = nullptr;

void atfork_child()                      // async-signal-safe: runs in the forked child
{
    if (!g_armed) return;
    RB r; r.n = 0;
    rb_s(&r, "forked child pid "); rb_dec(&r, getpid());
    rb_s(&r, " from "); rb_dec(&r, getppid());
    rb_s(&r, "\n");
    raw_append(VMP_TMPLOG, r.b, r.n);
}

void note_exit_call(const char *which, int code)
{
    if (!g_armed) return;
    RB r; r.n = 0;
    rb_s(&r, which); rb_s(&r, "("); rb_dec(&r, code); rb_s(&r, ") pid="); rb_dec(&r, getpid());
    rb_s(&r, " tid="); rb_dec(&r, syscall(SYS_gettid)); rb_s(&r, " ppid="); rb_dec(&r, getppid());
    rb_s(&r, " up_ms="); rb_dec(&r, now_ms()); rb_s(&r, " started="); rb_dec(&r, g_started.load()); rb_s(&r, "\n");
    raw_append(VMP_TMPLOG2, r.b, r.n);
    raw_append(VMP_EXITLOG, r.b, r.n);
}

// Lazy start, called only from gst factory/parse/bin_add interposers. true = probe active.
bool maybe_start()
{
    if (!g_armed) return false;
    if (g_started.load(std::memory_order_acquire)) return g_enabled;
    if (getpid() == g_ctor_pid && now_ms() - g_ctor_ms < 3000) return false;      // still in the pre-fork window
    int e = 0;
    if (!g_started.compare_exchange_strong(e, 1)) return g_enabled;
    LOG("vmprobe: lazy start in pid %d (ctor pid %d, +%ld ms since load, v4, hot=%d)", static_cast<int>(getpid()), g_ctor_pid,
        now_ms() - g_ctor_ms, g_hot ? 1 : 0);
    install_handlers();
    atexit(vmp_atexit_cb);
    LOG("vmprobe: fatal signal handlers installed");
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 128 * 1024);
    pthread_t th;
    if (pthread_create(&th, &at, probe_main, nullptr) == 0) pthread_detach(th);
    else LOG("vmprobe: pthread_create failed");
    pthread_attr_destroy(&at);
    g_enabled = true;
    return true;
}

} // namespace

__attribute__((constructor))
static void vmprobe_init()
{
    bool me = is_carplayd();
    tmp_note(me ? "ACTIVE (carplayd, armed; probe starts lazily)" : "inactive (not carplayd)");
    if (!me) return;
    if (access(VMP_CRASH_TMP, F_OK) == 0 || latched()) {
        tmp_note("INACTIVE (latch: earlier crash/disabled)");
        return;
    }
    g_hot = access("/jci/vmprobe/hot_on", F_OK) == 0;
    g_ctor_pid = getpid();
    g_ctor_ms = now_ms();
    g_real_exit = reinterpret_cast<exit_fn_t>(dlsym(RTLD_NEXT, "exit"));
    g_real__exit = reinterpret_cast<exit_fn_t>(dlsym(RTLD_NEXT, "_exit"));
    g_real_Exit = reinterpret_cast<exit_fn_t>(dlsym(RTLD_NEXT, "_Exit"));
    pthread_atfork(nullptr, nullptr, atfork_child);
    g_armed = true;
}

__attribute__((destructor))
static void vmprobe_fini() { note_exit(); }

// exit/_exit/_Exit: asm labels avoid libc header exception-spec conflicts across toolchains.
extern "C" VMP_EXPORT void vmp_exit_i(int c) __asm__("exit") __attribute__((noreturn));
extern "C" VMP_EXPORT void vmp_exit_i(int c)
{
    note_exit_call("exit", c);
    if (g_real_exit) g_real_exit(c);
    for (;;) syscall(SYS_exit_group, c);
}
extern "C" VMP_EXPORT void vmp__exit_i(int c) __asm__("_exit") __attribute__((noreturn));
extern "C" VMP_EXPORT void vmp__exit_i(int c)
{
    note_exit_call("_exit", c);
    if (g_real__exit) g_real__exit(c);
    for (;;) syscall(SYS_exit_group, c);
}
extern "C" VMP_EXPORT void vmp_Exit_i(int c) __asm__("_Exit") __attribute__((noreturn));
extern "C" VMP_EXPORT void vmp_Exit_i(int c)
{
    note_exit_call("_Exit", c);
    if (g_real_Exit) g_real_Exit(c);
    for (;;) syscall(SYS_exit_group, c);
}

// ================================================================= LD_PRELOAD interposers (observe only)
extern "C" VMP_EXPORT
void *gst_element_factory_make(const char *factoryname, const char *name)
{
    typedef void *(*fn_t)(const char *, const char *);
    static fn_t real = nullptr;
    if (!real) real = reinterpret_cast<fn_t>(dlsym(RTLD_NEXT, "gst_element_factory_make"));
    if (!real) return nullptr;
    maybe_start();
    FIRST_CALL("gst_element_factory_make");
    void *el = real(factoryname, name);
    after_make(el, factoryname, name);
    return el;
}

extern "C" VMP_EXPORT
void *gst_element_factory_create(void *factory, const char *name)
{
    typedef void *(*fn_t)(void *, const char *);
    static fn_t real = nullptr;
    if (!real) real = reinterpret_cast<fn_t>(dlsym(RTLD_NEXT, "gst_element_factory_create"));
    if (!real) return nullptr;
    maybe_start();
    FIRST_CALL("gst_element_factory_create");
    void *el = real(factory, name);
    if (g_enabled && el && factory) {
        resolve();
        if (g.feat_name) after_make(el, g.feat_name(factory), name);
    }
    return el;
}

extern "C" VMP_EXPORT
void *gst_parse_launch(const char *desc, void **err)
{
    typedef void *(*fn_t)(const char *, void **);
    static fn_t real = nullptr;
    if (!real) real = reinterpret_cast<fn_t>(dlsym(RTLD_NEXT, "gst_parse_launch"));
    if (!real) return nullptr;
    maybe_start();
    FIRST_CALL("gst_parse_launch");
    void *p = real(desc, err);
    if (g_enabled) { log_pipeline(desc); if (p) scan_bin(p, "pipeline"); }
    return p;
}

extern "C" VMP_EXPORT
void *gst_parse_launch_full(const char *desc, void *ctx, int flags, void **err)
{
    typedef void *(*fn_t)(const char *, void *, int, void **);
    static fn_t real = nullptr;
    if (!real) real = reinterpret_cast<fn_t>(dlsym(RTLD_NEXT, "gst_parse_launch_full"));
    if (!real) return nullptr;
    maybe_start();
    FIRST_CALL("gst_parse_launch_full");
    void *p = real(desc, ctx, flags, err);
    if (g_enabled) { log_pipeline(desc); if (p) scan_bin(p, "pipeline"); }
    return p;
}

// gst_bin_add(bin, el): hierarchy for pipelines built by API calls.
extern "C" VMP_EXPORT
int gst_bin_add(void *bin, void *el)
{
    typedef int (*fn_t)(void *, void *);
    static fn_t real = nullptr;
    if (!real) real = reinterpret_cast<fn_t>(dlsym(RTLD_NEXT, "gst_bin_add"));
    if (!real) return 0;
    maybe_start();
    FIRST_CALL("gst_bin_add");
    int r = real(bin, el);
    if (g_enabled && r && g_nbin.fetch_add(1) < 600) {
        resolve();
        char bn[64], en[64];
        obj_name_copy(bin, bn, sizeof bn); obj_name_copy(el, en, sizeof en);
        void *f = (g.el_factory && el) ? g.el_factory(el) : nullptr;
        LOG("vmprobe: bin_add bin=%p(%s) el=%p(%s) factory=%s", bin, bn, el, en, (f && g.feat_name) ? g.feat_name(f) : "(bin)");
    }
    return r;
}

// Hot path: pure pass-through unless /jci/vmprobe/hot_on existed when the probe loaded (g_hot).
extern "C" VMP_EXPORT
int gst_pad_push(void *pad, void *buf)
{
    typedef int (*fn_t)(void *, void *);
    static fn_t real = nullptr;
    if (!real) real = reinterpret_cast<fn_t>(dlsym(RTLD_NEXT, "gst_pad_push"));
    if (!real) return -5;                                   // GST_FLOW_ERROR
    if (!g_hot) return real(pad, buf);
    FIRST_CALL("gst_pad_push");
    if (g_enabled && pad && g_res_done.load(std::memory_order_relaxed)) hook_note(pad, 0, buf, true);   // before: push consumes buf
    return real(pad, buf);
}

extern "C" VMP_EXPORT
int gst_app_src_push_buffer(void *appsrc, void *buf)
{
    typedef int (*fn_t)(void *, void *);
    static fn_t real = nullptr;
    if (!real) real = reinterpret_cast<fn_t>(dlsym(RTLD_NEXT, "gst_app_src_push_buffer"));
    if (!real) return -5;
    if (!g_hot) return real(appsrc, buf);
    FIRST_CALL("gst_app_src_push_buffer");
    if (g_enabled && appsrc) { resolve(); hook_note(appsrc, 1, buf, false); }
    return real(appsrc, buf);
}

extern "C" VMP_EXPORT
void *gst_app_sink_pull_buffer(void *appsink)
{
    typedef void *(*fn_t)(void *);
    static fn_t real = nullptr;
    if (!real) real = reinterpret_cast<fn_t>(dlsym(RTLD_NEXT, "gst_app_sink_pull_buffer"));
    if (!real) return nullptr;
    if (!g_hot) return real(appsink);
    void *b = real(appsink);
    FIRST_CALL("gst_app_sink_pull_buffer");
    if (g_enabled && appsink && b) { resolve(); hook_note(appsink, 2, b, false); }
    return b;
}
#endif // VMPROBE_DIAG
