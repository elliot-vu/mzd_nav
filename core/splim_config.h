/* splim_config.h — file config `enabled=0|1\nsource=waze|vietmap|hkt\nlanes=0|1|2\nautostreet=0|1|2\n` + phân tích query HTTP.
 *
 * Giống hệt hành vi splimctl cũ: mặc định bật + nguồn waze; ghi nguyên tử
 * (tmp + fsync + rename). Hàm thuần/không trạng thái ẩn -> thread-safe miễn là
 * các luồng không ghi cùng 1 file đồng thời (engine chỉ có 1 luồng ghi: ctl). */
#ifndef SPLIM_CONFIG_H
#define SPLIM_CONFIG_H

#ifdef __cplusplus
extern "C" {
#endif

#define SPLIM_NSOURCES 3   /* 0 = waze, 2 = hkt (idx như waze, file riêng), 1 = vietmap (OCR biển Vietmap Live trên màn CarPlay, không dùng idx) */
#define SPLIM_SRC_VIETMAP 1
#define SPLIM_SRC_HKT 2

typedef struct {
    int enabled;   /* 0/1 */
    int source;    /* 0..SPLIM_NSOURCES-1 */
    int lanes;     /* 0 tắt / 1 bật / 2 demo: hướng dẫn làn (mặc định 1; file cũ không có khoá -> 1) */
    int autostreet; /* 0 off, 1 Settings (ghi registry), 2 HUD direct (VBS): tự chuyển HUD Navigation Street(4)<->Lane(3) khi có hint làn (mặc định 0; file cũ -> 0) */
} SplimConfig;

const char *splim_source_name(int idx);

/* Đọc file; thiếu file/dòng -> mặc định (enabled=1, source=0=waze). Trả 1 nếu file đọc được, 0 nếu không. */
int  splim_config_read(const char *path, SplimConfig *cfg);

/* Ghi nguyên tử. 0 = OK, -1 = lỗi. */
int  splim_config_write(const char *path, const SplimConfig *cfg);

/* Áp 1 dòng request HTTP ("GET /splimd?enabled=1&source=cycle HTTP/1.1") vào cfg:
 * enabled=0|1, toggle=<bất kỳ>, source=waze|vietmap|hkt|cycle (cycle xoay 0->1->0), lanes=0|1|2, lanes_toggle=<bất kỳ> (xoay 0->1->2->0), autostreet=0..2, autostreet_toggle=<bất kỳ> (xoay 0->1->2->0). Trả 1 nếu request có query
 * (caller nên ghi config), 0 nếu không có '?'. */
int  splim_config_apply_query(const char *reqline, SplimConfig *cfg);

#ifdef __cplusplus
}
#endif
#endif
