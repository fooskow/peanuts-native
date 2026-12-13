// PEANUTS (fork): the plat.h services t_fpslock.c links against, for a static aarch64-linux-android test binary run under qemu-user (.github/workflows/fork-apk.yml).
// The Apple host had them inline (plat_apple.h); plat_android.c, the Android host's, needs the whole host. The test reads only its own memory, so plat_mem_read is a
// copy; the clock is CLOCK_MONOTONIC, as plat_android.c's.
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
int plat_mem_read(uint64_t addr, void *out, size_t len) { memcpy(out, (const void *)(uintptr_t)addr, len); return 0; }
uint64_t plat_abs_time(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
void plat_wait_until(uint64_t abs) {
    struct timespec t = { (time_t)(abs / 1000000000ull), (long)(abs % 1000000000ull) };
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL) == EINTR) {}
}
uint64_t now_ns(void) { return plat_abs_time(); }
