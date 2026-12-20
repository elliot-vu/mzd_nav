/* splim_config.h — file config `source=waze|hkt\nfallback=0|1\nautostreet=0|1|2\n` + phân tích query HTTP.
 *
 * Giống hệt hành vi splimctl cũ: mặc định nguồn hkt + fallback bật; ghi nguyên tử
 * (tmp + fsync + rename). Hàm thuần/không trạng thái ẩn -> thread-safe miễn là
 * các luồng không ghi cùng 1 file đồng thời (engine chỉ có 1 luồng ghi: ctl). */
#ifndef SPLIM_CONFIG_H
#define SPLIM_CONFIG_H

#ifdef __cplusplus
extern "C" {
#endif

#define SPLIM_NSOURCES 2   /* 0 = waze, 1 = hkt (nguồn dữ liệu bản đồ cho splim; Vietmap luôn ưu tiên cao nhất, không phải nguồn ở đây) */
#define SPLIM_SRC_HKT 1

typedef struct {
    int source;    /* 0..SPLIM_NSOURCES-1 */
    int fallback;  /* 0/1: 1 = đẩy limit + làn splim sang navigation_hud_svc (hiện khi Vietmap không có); 0 = engine vẫn match/detect nhưng không activate splim/lane (mặc định 1) */
    int autostreet; /* 0 off, 1 Settings (ghi registry), 2 HUD direct (VBS): tự chuyển HUD Navigation Street(4)<->Lane(3) khi có hint làn (mặc định 0; file cũ -> 0) */
} SplimConfig;

const char *splim_source_name(int idx);

/* Đọc file; thiếu file/dòng -> mặc định (source=1=hkt, fallback=1). Di cư (độc lập thứ tự dòng): `enabled=0` cũ không kèm khoá fallback -> fallback=0;
 * thiếu fallback -> 1; khoá fallback tường minh luôn thắng; `source=vietmap` cũ -> hkt; `enabled=`/`lanes=` cũ bị bỏ qua và biến mất ở lần ghi sau.
 * Không phụ thuộc thứ tự dòng. Trả 1 nếu file đọc được, 0 nếu không. */
int  splim_config_read(const char *path, SplimConfig *cfg);

/* Ghi nguyên tử. 0 = OK, -1 = lỗi. */
int  splim_config_write(const char *path, const SplimConfig *cfg);

/* Áp 1 dòng request HTTP ("GET /splimd?source=cycle HTTP/1.1") vào cfg:
 * source=waze|hkt|cycle (cycle xoay 0->1->0; giá trị lạ như vietmap bị bỏ qua), fallback=0|1, fallback_toggle=<bất kỳ>, autostreet=0..2, autostreet_toggle=<bất kỳ> (xoay 0->1->2->0). Trả 1 nếu request có query
 * (caller nên ghi config), 0 nếu không có '?'. */
int  splim_config_apply_query(const char *reqline, SplimConfig *cfg);

#ifdef __cplusplus
}
#endif
#endif
