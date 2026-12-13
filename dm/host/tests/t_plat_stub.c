// PEANUTS (fork): the plat.h services t_fpslock.c links against, for a static aarch64-linux-android test binary run under qemu-user (.github/workflows/fork-apk.yml).
// The Apple host had them inline (plat_apple.h); plat_android.c, the Android host's, needs the whole host. plat_mem_read must fail on an address that is not mapped, as
// the host's does (the tests hand sead_pin a controller at 0x1234000 that nothing maps): the bytes go through a pipe, whose write answers EFAULT for such an address, also
// under qemu-user. The clock is CLOCK_MONOTONIC, as plat_android.c's.
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
int plat_mem_read(uint64_t addr, void *out, size_t len) {
    static int fd[2] = { -1, -1 };
    if (fd[0] < 0 && pipe(fd)) return -1;
    for (size_t done = 0; done < len;) {
        size_t n = len - done > 4096 ? 4096 : len - done;
        ssize_t w = write(fd[1], (const void *)(uintptr_t)(addr + done), n);
        if (w <= 0) return -1;
        for (ssize_t got = 0; got < w;) { ssize_t r = read(fd[0], (char *)out + done + got, (size_t)(w - got)); if (r <= 0) return -1; got += r; }
        done += (size_t)w;
    }
    return 0;
}
uint64_t plat_abs_time(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
void plat_wait_until(uint64_t abs) {
    struct timespec t = { (time_t)(abs / 1000000000ull), (long)(abs % 1000000000ull) };
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL) == EINTR) {}
}
uint64_t now_ns(void) { return plat_abs_time(); }
