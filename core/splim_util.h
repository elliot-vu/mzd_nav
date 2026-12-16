/* splim_util.h — đồng hồ monotonic + ngủ ms (thread-safe, không trạng thái). */
#ifndef SPLIM_UTIL_H
#define SPLIM_UTIL_H

#ifdef __cplusplus
extern "C" {
#endif

/* ms từ CLOCK_MONOTONIC. Khi build vào .so (SPLIM_SYSCALL_CLOCK) gọi thẳng
 * syscall(SYS_clock_gettime) để KHÔNG phải link -lrt (glibc 2.11 của xe để
 * clock_gettime trong librt) -> không thêm NEEDED mới cho jciCARPLAY. */
long splim_now_ms(void);

/* ngủ ms (nanosleep, tự nối lại khi bị EINTR). */
void splim_sleep_ms(long ms);

#ifdef __cplusplus
}
#endif
#endif
