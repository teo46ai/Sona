// Presentation conversion seccomp network filter (iteration 19, AUD-SANDBOX-001). Linux ONLY (x86_64/aarch64).
// The filter is installed in a child process and checked: AF_INET/AF_INET6 socket EPERM, AF_UNIX free, io_uring_setup EPERM,
// (x86_64) the 32-bit compatibility int 0x80 call blocked. No network traffic is produced.
#include "convert/ChildSandbox.h"

#include <sys/socket.h>
#include <cstdio>

static int run(int (*fn)()) {
    const pid_t p = fork();
    if (p == 0) _exit(fn());
    int st = 0;
    waitpid(p, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : 100 + WTERMSIG(st);
}

static int childMain() {
    if (!convert::sb_detail::installNetFilter()) return 10;
    errno = 0;
    if (socket(AF_INET, SOCK_DGRAM, 0) >= 0 || errno != EPERM) return 11;
    errno = 0;
    if (socket(AF_INET6, SOCK_STREAM, 0) >= 0 || errno != EPERM) return 12;
    const int u = socket(AF_UNIX, SOCK_STREAM, 0);
    if (u < 0) return 13;
    ::close(u);
    errno = 0;
    if (::syscall(425 /*io_uring_setup*/, 8, nullptr) != -1 || errno != EPERM) return 14;
#if defined(__x86_64__)
    // 32-bit compatibility path: eax=102 (socketcall) int 0x80. The filter must return EPERM on architecture mismatch.
    // If IA32 emulation is off in the kernel ENOSYS (-38) arrives: counted as blocked but noted.
    long ret;
    asm volatile("int $0x80" : "=a"(ret) : "a"(102), "b"(1), "c"(0) : "memory");
    if (ret == -EPERM) return 0;
    return ret == -ENOSYS ? 2 : 15;
#else
    return 0;
#endif
}

int main() {
    const int rc = run(childMain);
    if (rc == 0) { std::printf("ALL CHECKS PASSED\n"); return 0; }
    if (rc == 2) { std::printf("ALL CHECKS PASSED (int 0x80: no IA32 emulation in the kernel, ENOSYS)\n"); return 0; }
    std::printf("FAILED: child exit code %d\n", rc);
    return 1;
}
