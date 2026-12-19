/* splim_index.c — xem splim_index.h. Thuật toán match lấy nguyên từ splimd.c cũ. */
#define _GNU_SOURCE
#include "splim_index.h"
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---------- tham số thuật toán (có thể tinh chỉnh) ---------- */
#define MAX_DIST_M      40.0   /* vượt quá -> không coi là khớp              */
#define MAX_ANG_DEG     60.0   /* lệch hướng quá -> loại (khi tin được hướng)*/
#define ANGLE_W         0.50   /* mét phạt cho mỗi độ lệch hướng trong score */
#define SWITCH_MARGIN_M 15.0   /* đường mới phải hơn đường hiện tại ngần này  */
#define SWITCH_STREAK   3      /* ...trong liên tiếp bấy nhiêu fix mới đổi    */

#define SEG_SZ   22
#define CELL_SZ  12
#define HDR_SZ   64
#define SPLIM_PI 3.14159265358979323846

/* ---------- đọc số từ bộ nhớ packed (an toàn alignment) ---------- */
static inline int32_t  rd_i32(const uint8_t *p){ int32_t v; memcpy(&v,p,4); return v; }
static inline uint32_t rd_u32(const uint8_t *p){ uint32_t v; memcpy(&v,p,4); return v; }
static inline uint64_t rd_u64(const uint8_t *p){ uint64_t v; memcpy(&v,p,8); return v; }

static void set_err(char *err, size_t cap, const char *msg){
    if (err && cap) snprintf(err, cap, "%s", msg);
}

int splim_index_open(SplimIndex *ix, const char *path, char *err, size_t errcap)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0){
        char m[200]; snprintf(m, sizeof m, "open %s: %s", path, strerror(errno));
        set_err(err, errcap, m); return -1;
    }
    struct stat st;
    if (fstat(fd, &st) < 0 || st.st_size < HDR_SZ){
        close(fd); set_err(err, errcap, "file qua nho / fstat loi"); return -1;
    }
    uint64_t flen = (uint64_t)st.st_size;
    void *m = mmap(NULL, (size_t)flen, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (m == MAP_FAILED){ set_err(err, errcap, "mmap that bai"); return -1; }
    const uint8_t *b = (const uint8_t *)m;

    const char *bad = NULL;
    uint32_t ncols = rd_u32(b+20), nrows = rd_u32(b+24), ncells = rd_u32(b+28);
    uint32_t nsegrefs = rd_u32(b+32), nsegs = rd_u32(b+36);
    uint64_t off_cells = rd_u64(b+40), off_segids = rd_u64(b+48), off_segs = rd_u64(b+56);
    uint16_t ver; memcpy(&ver, b+4, 2);
    int32_t cell_e7 = rd_i32(b+16);

    if (memcmp(b, "VNSL", 4) != 0) bad = "magic sai";
    else if (ver != 1) bad = "version khong ho tro";
    else if (cell_e7 <= 0) bad = "cell <= 0";
    else if (ncols == 0 || nrows == 0 || ncols > 100000u || nrows > 100000u) bad = "ncols/nrows vo ly";
    else if ((uint64_t)ncells > (uint64_t)ncols * nrows) bad = "ncells > luoi";
    else if (off_cells < HDR_SZ || off_segids < HDR_SZ || off_segs < HDR_SZ) bad = "offset nam trong header";
    else if (off_cells > flen || (uint64_t)ncells * CELL_SZ > flen - off_cells) bad = "cell dir vuot file";
    else if (off_segids > flen || (uint64_t)nsegrefs * 4u > flen - off_segids) bad = "segids vuot file";
    else if (off_segs > flen || (uint64_t)nsegs * SEG_SZ > flen - off_segs) bad = "segs vuot file";
    if (bad){ munmap(m, (size_t)flen); set_err(err, errcap, bad); return -1; }

    ix->base = b; ix->len = (size_t)flen;
    ix->lat0 = rd_i32(b+8)  / 1e7;
    ix->lon0 = rd_i32(b+12) / 1e7;
    ix->cell = cell_e7 / 1e7;
    ix->ncols = ncols; ix->nrows = nrows; ix->ncells = ncells;
    ix->nsegrefs = nsegrefs; ix->nsegs = nsegs;
    ix->cells  = b + off_cells;
    ix->segids = b + off_segids;
    ix->segs   = b + off_segs;
    return 0;
}

void splim_index_close(SplimIndex *ix)
{
    if (ix && ix->base){ munmap((void *)ix->base, ix->len); }
    if (ix) memset(ix, 0, sizeof *ix);
}

void splim_match_init(SplimMatchState *ms){ ms->cur_way = -1; ms->pending_way = -1; ms->pending_cnt = 0; }

/* tìm ô theo key (cell dir sắp tăng dần) -> trả index hàng, hoặc -1 */
static int cell_find(const SplimIndex *ix, int32_t key){
    int lo = 0, hi = (int)ix->ncells - 1;
    while (lo <= hi){
        int mid = (lo + hi) >> 1;
        int32_t k = rd_i32(ix->cells + (size_t)mid*CELL_SZ);
        if (k == key) return mid;
        if (k < key) lo = mid + 1; else hi = mid - 1;
    }
    return -1;
}

/* khoảng cách điểm gốc(0,0) tới đoạn AB (mét) */
static double pt_seg_dist(double ax,double ay,double bx,double by){
    double dx=bx-ax, dy=by-ay, L2=dx*dx+dy*dy;
    double t = (L2<=1e-9) ? 0.0 : (-(ax*dx+ay*dy))/L2;   /* chiếu gốc lên AB */
    if (t<0) t=0; else if (t>1) t=1;
    double cx=ax+t*dx, cy=ay+t*dy;
    return hypot(cx,cy);
}
static double norm360(double a){ while(a<0)a+=360; while(a>=360)a-=360; return a; }
static double angdiff(double a,double b){ double d=fabs(norm360(a)-norm360(b));
    if(d>180)d=360-d; return d; }

static double bearing_xy(double dx,double dy){ return norm360(atan2(dx,dy)*180.0/SPLIM_PI); }

/* ngoại lệ topo: tối đa số đoạn nhớ trong 1 lần quét (tràn -> tắt ngoại lệ) */
#define TOPO_MAX_CUR  64
#define TOPO_MAX_CAND 128
#define TOPO_END_TOL_M 3.0
#define TOPO_TURN_TOL 55.0   /* = SPLIM_CHAIN_TURN_TOL */
typedef struct { int32_t la1, lo1, la2, lo2; } TopoSeg;
typedef struct { uint32_t way; TopoSeg s; } TopoCand;

void splim_match(const SplimIndex *ix, SplimMatchState *ms,
                 double lat, double lon, double course, int have_hdg,
                 int *out_val, int *out_mode, uint32_t *out_way)
{
    double mlat = 111320.0;
    double mlon = 111320.0 * cos(lat * SPLIM_PI/180.0);
    double cold = floor((lon - ix->lon0)/ix->cell);
    double rowd = floor((lat - ix->lat0)/ix->cell);
    /* toạ độ NaN/ngoài lưới quá xa -> không khớp (tránh UB khi ép sang int) */
    if (!(fabs(cold) < 1e6) || !(fabs(rowd) < 1e6)){
        ms->cur_way=-1; ms->pending_way=-1; ms->pending_cnt=0;
        *out_val=0; *out_mode=SPLIM_MODE_NONE; if(out_way) *out_way=0; return;
    }
    int col = (int)cold;
    int row = (int)rowd;

    double best_score = 1e18; int64_t best_way=-1; int best_val=0, best_fl=0;
    double cur_score  = 1e18;                      int cur_val=0,  cur_fl=0;
    /* dữ liệu cho ngoại lệ topo (đổi đường ngay khi xe qua mút way hiện tại) */
    TopoSeg cur_segs[TOPO_MAX_CUR]; uint32_t cur_si[TOPO_MAX_CUR]; int ncur = 0, cur_ovf = 0;
    TopoCand cands[TOPO_MAX_CAND]; int ncand = 0, cand_ovf = 0;
    TopoSeg cur_best; int cur_best_fwd = 0; double cur_bax=0,cur_bay=0,cur_bbx=0,cur_bby=0;
    memset(&cur_best, 0, sizeof cur_best);

    for (int dc=-1; dc<=1; dc++) for (int dr=-1; dr<=1; dr++){
        int c=col+dc, r=row+dr;
        if (c<0||c>=(int)ix->ncols||r<0||r>=(int)ix->nrows) continue;
        int ci = cell_find(ix, r*(int)ix->ncols + c);
        if (ci < 0) continue;
        uint32_t start = rd_u32(ix->cells + (size_t)ci*CELL_SZ + 4);
        uint32_t cnt   = rd_u32(ix->cells + (size_t)ci*CELL_SZ + 8);
        /* kiểm biên: ô hỏng -> bỏ qua, không đọc ngoài mảng segids */
        if ((uint64_t)start + cnt > ix->nsegrefs) continue;
        for (uint32_t j=0;j<cnt;j++){
            uint32_t si = rd_u32(ix->segids + ((size_t)start+j)*4);
            if (si >= ix->nsegs) continue;
            const uint8_t *s = ix->segs + (size_t)si*SEG_SZ;
            double la1=rd_i32(s)   /1e7, lo1=rd_i32(s+4)/1e7;
            double la2=rd_i32(s+8) /1e7, lo2=rd_i32(s+12)/1e7;
            int val = s[16]; int fl = s[17];
            uint32_t way = rd_u32(s+18);
            TopoSeg tsg; tsg.la1=rd_i32(s); tsg.lo1=rd_i32(s+4); tsg.la2=rd_i32(s+8); tsg.lo2=rd_i32(s+12);
            if (ms->cur_way >= 0 && (int64_t)way == ms->cur_way){
                int dup = 0;
                for (int k=0;k<ncur;k++) if (cur_si[k]==si){ dup=1; break; }
                if (!dup){
                    if (ncur < TOPO_MAX_CUR){ cur_si[ncur]=si; cur_segs[ncur]=tsg; ncur++; }
                    else cur_ovf = 1;
                }
            }

            double ax=(lo1-lon)*mlon, ay=(la1-lat)*mlat;
            double bx=(lo2-lon)*mlon, by=(la2-lat)*mlat;
            double dist = pt_seg_dist(ax,ay,bx,by);
            if (dist > MAX_DIST_M) continue;

            int trusted = have_hdg;
            double ang = 0.0;
            if (trusted){
                double brg = norm360(atan2(bx-ax, by-ay) * 180.0/SPLIM_PI); /* A->B */
                int oneway = fl & 0x2;
                ang = oneway ? angdiff(course, brg)
                             : fmin(angdiff(course,brg), angdiff(course,brg+180.0));
                if (ang > MAX_ANG_DEG) continue;
            }
            double score = dist + (trusted ? ANGLE_W*ang : 0.0);

            if (score < best_score){ best_score=score; best_way=way; best_val=val; best_fl=fl; }
            if ((int64_t)way == ms->cur_way && score < cur_score){
                cur_score=score; cur_val=val; cur_fl=fl;
                if (trusted){
                    double brg = norm360(atan2(bx-ax, by-ay) * 180.0/SPLIM_PI);
                    cur_best = tsg; cur_bax=ax; cur_bay=ay; cur_bbx=bx; cur_bby=by;
                    cur_best_fwd = (fl & 0x2) ? 1 : (angdiff(course,brg) <= angdiff(course,brg+180.0));
                }
            }
            if (trusted && way != (uint32_t)ms->cur_way){
                if (ncand < TOPO_MAX_CAND){ cands[ncand].way=way; cands[ncand].s=tsg; ncand++; }
                else cand_ovf = 1;
            }
        }
    }

    int val, fl;
    if (ms->cur_way >= 0 && cur_score < 1e17){
        /* đang bám được đường hiện tại -> chỉ đổi nếu đường khác thắng rõ, bền */
        int topo = 0;
        if (best_way != ms->cur_way && have_hdg && !cur_ovf && !cand_ovf && ncur > 0){
            /* mút phía trước (theo hướng đi) của đoạn gần nhất của way hiện tại */
            int32_t fla = cur_best_fwd ? cur_best.la2 : cur_best.la1;
            int32_t flo = cur_best_fwd ? cur_best.lo2 : cur_best.lo1;
            double fx = cur_best_fwd ? cur_bbx : cur_bax, fy = cur_best_fwd ? cur_bby : cur_bay;  /* xe = gốc */
            double ox = cur_best_fwd ? cur_bax : cur_bbx, oy = cur_best_fwd ? cur_bay : cur_bby;
            double dx = fx-ox, dy = fy-oy, L = hypot(dx,dy);
            int occ = 0;
            for (int k=0;k<ncur;k++){
                if (cur_segs[k].la1==cur_segs[k].la2 && cur_segs[k].lo1==cur_segs[k].lo2) continue;
                if (cur_segs[k].la1==fla && cur_segs[k].lo1==flo) occ++;
                if (cur_segs[k].la2==fla && cur_segs[k].lo2==flo) occ++;
            }
            if (occ == 1 && L > 1e-6){
                /* toạ độ dọc theo hướng đi của xe so với mút: s = (xe - F)·dir */
                double sal = (-fx*dx - fy*dy)/L;
                if (sal >= -TOPO_END_TOL_M){
                    double tb = bearing_xy(dx,dy);
                    for (int k=0;k<ncand && !topo;k++){
                        if ((int64_t)cands[k].way != best_way) continue;
                        const TopoSeg *q = &cands[k].s;
                        int32_t ola, olo;
                        if (q->la1==fla && q->lo1==flo){ ola=q->la2; olo=q->lo2; }
                        else if (q->la2==fla && q->lo2==flo){ ola=q->la1; olo=q->lo1; }
                        else continue;
                        if (ola==fla && olo==flo) continue;
                        double ey = (double)(ola-fla)/1e7*mlat;
                        double ex = (double)(olo-flo)/1e7*mlon;
                        if (angdiff(tb, bearing_xy(ex,ey)) <= TOPO_TURN_TOL) topo = 1;
                    }
                }
            }
        }
        if (topo){
            ms->cur_way = best_way; ms->pending_way=-1; ms->pending_cnt=0;
            val=best_val; fl=best_fl;
        } else
        if (best_way != ms->cur_way && best_score + SWITCH_MARGIN_M < cur_score){
            if (ms->pending_way == best_way) ms->pending_cnt++;
            else { ms->pending_way = best_way; ms->pending_cnt = 1; }
            if (ms->pending_cnt >= SWITCH_STREAK){
                ms->cur_way = best_way; ms->pending_way=-1; ms->pending_cnt=0;
                val=best_val; fl=best_fl;
            } else { val=cur_val; fl=cur_fl; }   /* vẫn giữ đường cũ */
        } else {
            ms->pending_way=-1; ms->pending_cnt=0;
            val=cur_val; fl=cur_fl;
        }
    } else if (best_way >= 0){
        /* mất đường cũ (hoặc chưa có) -> bám ngay đường tốt nhất */
        ms->cur_way=best_way; ms->pending_way=-1; ms->pending_cnt=0;
        val=best_val; fl=best_fl;
    } else {
        ms->cur_way=-1; ms->pending_way=-1; ms->pending_cnt=0;
        *out_val=0; *out_mode=SPLIM_MODE_NONE; if(out_way) *out_way=0; return;
    }
    if(out_way) *out_way=(uint32_t)ms->cur_way;
    *out_val  = val;
    *out_mode = (fl & 0x1) ? SPLIM_MODE_STEADY : SPLIM_MODE_BLINK;   /* explicit vs suy luận */
}


int splim_way_forward(const SplimIndex *ix, uint32_t way,
                      double lat, double lon, double course, int have_hdg,
                      double max_m, SplimWayPath *out)
{
    int32_t vlat[256], vlon[256]; int nv = 0;
    int ea[256], eb[256]; int ne = 0;
    int deg[256]; int used[256];
    int seq[256]; int ns = 0;
    double Sx[256], Sy[256];
    int i, j, pass;
    if (!out) return -1;
    out->n = 0; out->ext_dx = out->ext_dy = 0;
    if (!ix || !have_hdg || !ix->cells || !ix->segids || !ix->segs) return -1;
    double mlat = 111320.0;
    double mlon = 111320.0 * cos(lat * SPLIM_PI/180.0);
    double cold = floor((lon - ix->lon0)/ix->cell);
    double rowd = floor((lat - ix->lat0)/ix->cell);
    if (!(fabs(cold) < 1e6) || !(fabs(rowd) < 1e6)) return -1;
    if (!(fabs(mlon) > 1e-3)) return -1;
    int col = (int)cold, row = (int)rowd;

    int full = 0;
    for (int dr = -2; dr <= 2 && !full; dr++) for (int dc = -2; dc <= 2 && !full; dc++){
        int c = col + dc, r = row + dr;
        if (c < 0 || r < 0 || (uint32_t)c >= ix->ncols || (uint32_t)r >= ix->nrows) continue;
        int ci = cell_find(ix, r*(int)ix->ncols + c);
        if (ci < 0) continue;
        uint32_t start = rd_u32(ix->cells + (size_t)ci*CELL_SZ + 4);
        uint32_t cnt   = rd_u32(ix->cells + (size_t)ci*CELL_SZ + 8);
        if ((uint64_t)start + cnt > ix->nsegrefs) continue;
        for (uint32_t k = 0; k < cnt; k++){
            uint32_t si = rd_u32(ix->segids + ((size_t)start + k)*4);
            if (si >= ix->nsegs) continue;
            const uint8_t *s = ix->segs + (size_t)si*22;
            if (rd_u32(s+18) != way) continue;
            int32_t q[4] = { rd_i32(s), rd_i32(s+4), rd_i32(s+8), rd_i32(s+12) };
            int id[2];
            for (pass = 0; pass < 2; pass++){
                int32_t la = q[pass*2], lo = q[pass*2+1];
                for (j = 0; j < nv; j++) if (vlat[j] == la && vlon[j] == lo) break;
                if (j == nv){
                    if (nv >= 256){ full = 1; break; }
                    vlat[nv] = la; vlon[nv] = lo; nv++;
                }
                id[pass] = j;
            }
            if (full) break;
            if (id[0] == id[1]) continue;
            int dup = 0;
            for (j = 0; j < ne; j++)
                if ((ea[j]==id[0] && eb[j]==id[1]) || (ea[j]==id[1] && eb[j]==id[0])){ dup = 1; break; }
            if (dup) continue;
            if (ne >= 256){ full = 1; break; }
            ea[ne] = id[0]; eb[ne] = id[1]; ne++;
        }
    }
    if (ne < 1) return -1;

    memset(deg, 0, sizeof deg); memset(used, 0, sizeof used);
    for (i = 0; i < ne; i++){ deg[ea[i]]++; deg[eb[i]]++; }
    int startv = -1;
    for (i = 0; i < nv; i++) if (deg[i] == 1){ startv = i; break; }
    if (startv < 0){
        double bd = 1e30;
        for (i = 0; i < nv; i++){
            double x = (vlon[i]/1e7 - lon)*mlon, y = (vlat[i]/1e7 - lat)*mlat;
            double d = hypot(x, y);
            if (d < bd){ bd = d; startv = i; }
        }
    }
    if (startv < 0) return -1;
    {
        int cur = startv; seq[ns++] = cur;
        for (int it = 0; it < nv + 1; it++){
            int found = -1, nxt = -1;
            for (i = 0; i < ne; i++){
                if (used[i]) continue;
                if (ea[i] == cur){ found = i; nxt = eb[i]; break; }
                if (eb[i] == cur){ found = i; nxt = ea[i]; break; }
            }
            if (found < 0) break;
            used[found] = 1; cur = nxt;
            if (ns >= 256) break;
            seq[ns++] = cur;
        }
    }
    if (ns < 2) return -1;

    int kk = 0; double tk = 0;
    for (pass = 0; pass < 2; pass++){
        for (i = 0; i < ns; i++){
            Sx[i] = (vlon[seq[i]]/1e7 - lon)*mlon;
            Sy[i] = (vlat[seq[i]]/1e7 - lat)*mlat;
        }
        double bestd = 1e30; kk = 0; tk = 0;
        for (i = 0; i < ns-1; i++){
            double vx = Sx[i+1]-Sx[i], vy = Sy[i+1]-Sy[i];
            double L2 = vx*vx + vy*vy, t = 0;
            if (L2 > 1e-9){
                t = ((0-Sx[i])*vx + (0-Sy[i])*vy)/L2;
                if (t < 0) t = 0; else if (t > 1) t = 1;
            }
            double pd = hypot(Sx[i]+t*vx, Sy[i]+t*vy);
            if (pd < bestd){ bestd = pd; kk = i; tk = t; }
        }
        if (pass == 0){
            double B = bearing_xy(Sx[kk+1]-Sx[kk], Sy[kk+1]-Sy[kk]);
            if (angdiff(course, B) > 90.0){
                for (i = 0, j = ns-1; i < j; i++, j--){ int t2 = seq[i]; seq[i] = seq[j]; seq[j] = t2; }
            } else break;
        }
    }
    double footx = Sx[kk] + tk*(Sx[kk+1]-Sx[kk]);
    double footy = Sy[kk] + tk*(Sy[kk+1]-Sy[kk]);
    out->lat[0] = lat + footy/mlat;
    out->lon[0] = lon + footx/mlon;
    out->n = 1;
    double arc = 0, prevx = footx, prevy = footy;
    for (i = kk+1; i < ns; i++){
        arc += hypot(Sx[i]-prevx, Sy[i]-prevy);
        out->lat[out->n] = vlat[seq[i]]/1e7;
        out->lon[out->n] = vlon[seq[i]]/1e7;
        out->n++;
        prevx = Sx[i]; prevy = Sy[i];
        if (arc >= max_m || out->n >= SPLIM_WAY_MAX_PTS) break;
    }
    if (out->n >= 2){
        double dx = (out->lon[out->n-1]-out->lon[out->n-2])*mlon;
        double dy = (out->lat[out->n-1]-out->lat[out->n-2])*mlat;
        double el = hypot(dx, dy);
        if (el > 1e-6){ out->ext_dx = dx/el; out->ext_dy = dy/el; }
        if (el < 0.5 && out->lat[out->n-1] == vlat[seq[ns-1]]/1e7 && out->lon[out->n-1] == vlon[seq[ns-1]]/1e7){
            /* chân chiếu bị kẹp ở đỉnh cuối -> cạnh cuối suy biến: lấy hướng đoạn THẬT cuối của way */
            for (i = ns-1; i >= 1; i--){
                double rx = (vlon[seq[i]] - vlon[seq[i-1]])/1e7*mlon;
                double ry = (vlat[seq[i]] - vlat[seq[i-1]])/1e7*mlat;
                double rl = hypot(rx, ry);
                if (rl >= 0.5){ out->ext_dx = rx/rl; out->ext_dy = ry/rl; break; }
            }
        }
    }
    return out->n >= 2 ? 0 : -1;
}

#define SPLIM_CHAIN_TURN_TOL 55.0   /* đổi hướng tối đa khi nối sang way kế (deg) */


int splim_way_chain(const SplimIndex *ix, uint32_t way0,
                    double lat, double lon, double course, int have_hdg,
                    double max_m, SplimChain *out)
{
    if (!out) return -1;
    out->n = 0;
    if (!ix || !have_hdg || !ix->cells || !ix->segids || !ix->segs) return -1;

    /* 1) polyline phía trước của way0 -> mút cuối + hướng vào mút */
    SplimWayPath wp;
    if (splim_way_forward(ix, way0, lat, lon, course, have_hdg, max_m, &wp) != 0 || wp.n < 2)
        return -1;

    double mlat = 111320.0;
    double mlon = 111320.0 * cos(lat * SPLIM_PI / 180.0);
    if (!(fabs(mlon) > 1e-3)) return -1;

    double cum = 0;
    for (int i = 1; i < wp.n; i++){
        double dx = (wp.lon[i] - wp.lon[i-1]) * mlon, dy = (wp.lat[i] - wp.lat[i-1]) * mlat;
        cum += hypot(dx, dy);
    }
    int32_t cur_lat = (int32_t)llround(wp.lat[wp.n-1] * 1e7);
    int32_t cur_lon = (int32_t)llround(wp.lon[wp.n-1] * 1e7);
    int32_t prv_lat = (int32_t)llround(wp.lat[wp.n-2] * 1e7);
    int32_t prv_lon = (int32_t)llround(wp.lon[wp.n-2] * 1e7);
    double cur_brg = bearing_xy((wp.lon[wp.n-1] - wp.lon[wp.n-2]) * mlon,
                                (wp.lat[wp.n-1] - wp.lat[wp.n-2]) * mlat);
    int degen = 0;
    {   /* cạnh cuối suy biến (xe đã vượt mút way, matcher còn giữ way cũ) */
        double ldx = (wp.lon[wp.n-1] - wp.lon[wp.n-2]) * mlon, ldy = (wp.lat[wp.n-1] - wp.lat[wp.n-2]) * mlat;
        if (wp.n == 2 && hypot(ldx, ldy) < 0.5 && (wp.ext_dx != 0.0 || wp.ext_dy != 0.0)){
            degen = 1;
            cur_brg = bearing_xy(wp.ext_dx, wp.ext_dy);
            double ov = ((lon - wp.lon[0]) * mlon) * wp.ext_dx + ((lat - wp.lat[0]) * mlat) * wp.ext_dy;
            if (!(ov > 0)) ov = 0; else if (ov > 40.0) ov = 40.0;
            cum = -ov;
        }
    }
    out->way[0] = way0;
    out->end_lat[0] = wp.lat[wp.n-1]; out->end_lon[0] = wp.lon[wp.n-1];
    out->cum_m[0] = cum; out->n = 1;

    double cold0 = floor((lon - ix->lon0) / ix->cell);
    double rowd0 = floor((lat - ix->lat0) / ix->cell);
    if (!(fabs(cold0) < 1e6) || !(fabs(rowd0) < 1e6)) return 0;
    int col = (int)cold0, row = (int)rowd0;

    /* 2) đi tiến: tại mút hiện tại, tìm segment nối (đầu mút CHÍNH XÁC trùng) có đổi hướng nhỏ nhất */
    for (int hop = 0; hop < SPLIM_CHAIN_MAX && cum < max_m; hop++){
        int found = 0; double best_hd = 1e30;
        int32_t bo_lat = 0, bo_lon = 0; uint32_t b_way = 0; double b_brg = 0, b_len = 0;
        for (int dr = -1; dr <= 1; dr++) for (int dc = -1; dc <= 1; dc++){
            int c = col + dc, r = row + dr;
            if (c < 0 || r < 0 || (uint32_t)c >= ix->ncols || (uint32_t)r >= ix->nrows) continue;
            int ci = cell_find(ix, r*(int)ix->ncols + c);
            if (ci < 0) continue;
            uint32_t start = rd_u32(ix->cells + (size_t)ci*CELL_SZ + 4);
            uint32_t cnt   = rd_u32(ix->cells + (size_t)ci*CELL_SZ + 8);
            if ((uint64_t)start + cnt > ix->nsegrefs) continue;
            for (uint32_t k = 0; k < cnt; k++){
                uint32_t si = rd_u32(ix->segids + ((size_t)start + k)*4);
                if (si >= ix->nsegs) continue;
                const uint8_t *s = ix->segs + (size_t)si*SEG_SZ;
                int32_t a_lat = rd_i32(s),   a_lon = rd_i32(s+4);
                int32_t b_lat = rd_i32(s+8), b_lon = rd_i32(s+12);
                uint32_t way  = rd_u32(s+18);
                int32_t o_lat, o_lon;
                if (a_lat == cur_lat && a_lon == cur_lon){ o_lat = b_lat; o_lon = b_lon; }
                else if (b_lat == cur_lat && b_lon == cur_lon){ o_lat = a_lat; o_lon = a_lon; }
                else continue;
                if (o_lat == cur_lat && o_lon == cur_lon) continue;   /* 0 chiều dài */
                if (!degen && o_lat == prv_lat && o_lon == prv_lon) continue;   /* quay lại */
                double odx = (o_lon - cur_lon)/1e7*mlon, ody = (o_lat - cur_lat)/1e7*mlat;
                double outb = bearing_xy(odx, ody);
                double hd = angdiff(cur_brg, outb);
                if (hd > SPLIM_CHAIN_TURN_TOL) continue;
                if (hd < best_hd){ found = 1; best_hd = hd; bo_lat = o_lat; bo_lon = o_lon;
                                   b_way = way; b_brg = outb; b_len = hypot(odx, ody); }
            }
        }
        if (!found) break;
        cum += b_len;
        if (out->n < SPLIM_CHAIN_MAX){
            out->way[out->n] = b_way;
            out->end_lat[out->n] = bo_lat/1e7; out->end_lon[out->n] = bo_lon/1e7;
            out->cum_m[out->n] = cum; out->n++;
        }
        prv_lat = cur_lat; prv_lon = cur_lon; degen = 0;
        cur_lat = bo_lat;  cur_lon = bo_lon;  cur_brg = b_brg;
    }
    return out->n >= 1 ? 0 : -1;
}
