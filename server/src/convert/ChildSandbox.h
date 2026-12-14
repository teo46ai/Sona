#pragma once
// Isolation of the presentation conversion child process. Linux ONLY; needs no privileges.
//
// Layers (all best effort + explicit reporting; with "require" conversion is refused if one cannot be set up):
//   - setsid + process group: the whole tree gets SIGKILL on timeout/cancel (kill(-pgid))
//   - rlimit: CPU, AS (virtual memory; only a cap against runaway address space), FSIZE, NOFILE, CORE=0
//   - physical memory budget: the parent watches the total RSS of the process group and kills the tree above it; the child
//     has oom_score_adj=1000 so a kernel OOM picks it before the main server
//   - Landlock (kernel ≥5.13): write only in the job directory; /usr,/lib,/etc (except telsiz)... read-only. The server
//     keys (/etc/telsiz) and the rest of the data directory (accounts, history, other files) are NOT ACCESSIBLE
//   - seccomp: socket(AF_INET/AF_INET6) → EPERM (no network; AF_UNIX allowed: LibreOffice's internal IPC)
//   - clean environment: PATH/HOME/TMPDIR point at the job directory, user input never reaches a shell/environment (argv to execve)
// This is NOT a container: no PID/mount namespace or cgroup memory limit (RLIMIT_AS is approximate). Full isolation with a
// separate user and systemd unit is listed as future work in docs/MEDIA_QUALITY_EXPERIENCE_PLAN.md.
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/landlock.h>
#include <linux/seccomp.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef SYS_landlock_create_ruleset
#define SYS_landlock_create_ruleset 444
#define SYS_landlock_add_rule 445
#define SYS_landlock_restrict_self 446
#endif

namespace convert {

enum class SandboxMode { Off, Auto, Require };

struct SandboxCaps {
    int landlockAbi = 0;      // 0 = none
    bool seccompNet = false;  // seccomp filtresi desteklenen mimaride
    std::string text() const {
        return "landlock ABI " + std::to_string(landlockAbi) + (landlockAbi ? "" : " (NONE)") + ", seccomp network block " +
               (seccompNet ? "var" : "YOK");
    }
};

namespace sb_detail {
constexpr uint64_t kFsV1 = (1ull << 13) - 1;   // EXECUTE..MAKE_SYM (13 bit)
inline int llAbi() {
    const long v = ::syscall(SYS_landlock_create_ruleset, nullptr, 0, 1u /* LANDLOCK_CREATE_RULESET_VERSION */);
    return v > 0 ? int(v) : 0;
}
inline uint64_t llHandled(int abi) {
    uint64_t m = kFsV1;
    if (abi >= 2) m |= (1ull << 13);   // REFER
    if (abi >= 3) m |= (1ull << 14);   // TRUNCATE
    return m;
}
constexpr bool seccompArchOk() {
#if defined(__x86_64__) || defined(__aarch64__)
    return true;
#else
    return false;
#endif
}
// socket(AF_INET|AF_INET6, ...) -> EPERM; everything else allowed
inline bool installNetFilter() {
#if defined(__x86_64__)
    constexpr uint32_t arch = AUDIT_ARCH_X86_64;
#elif defined(__aarch64__)
    constexpr uint32_t arch = AUDIT_ARCH_AARCH64;
#else
    return false;
#endif
    // Only TIGHTENING. The earlier version passed other architectures (32-bit compatibility: int 0x80 socketcall) and x32
    // numbers through; io_uring can create sockets in a way seccomp cannot see (IORING_OP_SOCKET, kernel ≥5.19).
    //   other architecture / x32 (nr & 0x40000000)  -> EPERM
    //   io_uring_setup/enter/register (425-427; same on x86_64 and aarch64) -> EPERM
    //   socket(AF_INET|AF_INET6)              -> EPERM; everything else allowed (AF_UNIX: LibreOffice's internal IPC)
    constexpr uint32_t kErr = SECCOMP_RET_ERRNO | (EPERM & SECCOMP_RET_DATA);
    sock_filter f[] = {
        /* 0  */ BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
        /* 1  */ BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, arch, 1, 0),
        /* 2  */ BPF_STMT(BPF_RET | BPF_K, kErr),
        /* 3  */ BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        /* 4  */ BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000u, 8, 0),
        /* 5  */ BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 425, 7, 0),
        /* 6  */ BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 426, 6, 0),
        /* 7  */ BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 427, 5, 0),
        /* 8  */ BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, uint32_t(SYS_socket), 0, 5),
        /* 9  */ BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[0])),
        /* 10 */ BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 2 /*AF_INET*/, 2, 0),
        /* 11 */ BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 10 /*AF_INET6*/, 1, 0),
        /* 12 */ BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
        /* 13 */ BPF_STMT(BPF_RET | BPF_K, kErr),
        /* 14 */ BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    sock_fprog prog{uint16_t(sizeof f / sizeof f[0]), f};
    if (::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) return false;
    return ::syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &prog) == 0;
}
}  // namespace sb_detail

inline SandboxCaps probeSandboxCaps() {
    SandboxCaps c;
    c.landlockAbi = sb_detail::llAbi();
    c.seccompNet = sb_detail::seccompArchOk();
    return c;
}

struct RunSpec {
    std::vector<std::string> argv;       // argv[0] is a full path or looked up in PATH (execvpe)
    std::string rwDir;                   // the only writable directory (HOME/TMPDIR/profile/output are here)
    std::string logPath;                 // stdout+stderr (en fazla fsizeBytes)
    std::vector<std::string> roPaths;    // extra read-only paths (e.g. system fonts)
    int timeoutSec = 300;
    uint64_t asBytes = 0;                // 0 = unlimited (RLIMIT_AS: virtual address space, NOT physical memory)
    uint64_t rssBudgetBytes = 0;         // 0 = no watching; the tree is killed if the group's total RSS exceeds this
    uint64_t fsizeBytes = 512ull << 20;
    SandboxMode mode = SandboxMode::Auto;
    std::vector<std::string> denyEtc = {"telsiz", "sona"};   // excluded from the read-only list under /etc
};

struct RunOut {
    int exitCode = -1;
    int signal = 0;
    bool timedOut = false;
    bool cancelled = false;
    bool spawnFailed = false;
    bool landlockApplied = false;
    bool seccompApplied = false;
    bool memExceeded = false;      // RSS budget exceeded, tree killed
    int pid = 0;                   // child (process group leader)
    int landlockAbi = 0;
    uint64_t peakRssBytes = 0;     // peak total RSS of the process group (sampled every ~40 ms)
    uint64_t peakVmBytes = 0;      // highest VmPeak of a single process (compared with RLIMIT_AS)
    uint64_t durationMs = 0;
    std::string err;
};

namespace sb_detail {
// Total RSS and highest VmPeak of the processes whose session (setsid) is sid. Reads /proc only.
inline void sessionMem(int sid, uint64_t& rssSum, uint64_t& vmPeakMax) {
    rssSum = 0;
    vmPeakMax = 0;
    DIR* d = ::opendir("/proc");
    if (!d) return;
    char path[300], buf[1024];
    while (const dirent* e = ::readdir(d)) {
        if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
        std::snprintf(path, sizeof path, "/proc/%s/stat", e->d_name);
        int fd = ::open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        ssize_t n = ::read(fd, buf, sizeof buf - 1);
        ::close(fd);
        if (n <= 0) continue;
        buf[n] = 0;
        const char* rp = std::strrchr(buf, ')');   // comm may contain spaces/parentheses: fields after the last ')'
        if (!rp) continue;
        char state = 0;
        int ppid = 0, pgrp = 0, session = 0;
        if (std::sscanf(rp + 2, "%c %d %d %d", &state, &ppid, &pgrp, &session) != 4) continue;
        if (session != sid && pgrp != sid) continue;
        std::snprintf(path, sizeof path, "/proc/%s/status", e->d_name);
        fd = ::open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        char st[4096];
        n = ::read(fd, st, sizeof st - 1);
        ::close(fd);
        if (n <= 0) continue;
        st[n] = 0;
        if (const char* v = std::strstr(st, "VmPeak:")) vmPeakMax = std::max<uint64_t>(vmPeakMax, std::strtoull(v + 7, nullptr, 10) << 10);
        if (const char* v = std::strstr(st, "VmRSS:")) rssSum += std::strtoull(v + 6, nullptr, 10) << 10;
    }
    ::closedir(d);
}
}  // namespace sb_detail

// Runs the child process. pgidSlot: process group id while running (for kill(-pgid) from outside); cancel: killed once true.
inline RunOut runChild(const RunSpec& s, std::atomic<int>& pgidSlot, const std::atomic<bool>& cancel) {
    RunOut out;
    if (s.argv.empty()) { out.spawnFailed = true; out.err = "empty argv"; return out; }
    // ---- preparation in the parent (only async-signal-safe calls in the child)
    std::vector<std::string> envs = {"PATH=/usr/local/bin:/usr/bin:/bin", "HOME=" + s.rwDir + "/home", "TMPDIR=" + s.rwDir + "/tmp",
                                     "XDG_CACHE_HOME=" + s.rwDir + "/cache", "XDG_CONFIG_HOME=" + s.rwDir + "/config",
                                     "LANG=C.UTF-8", "SAL_USE_VCLPLUGIN=svp", "SAL_DISABLE_OPENCL=1"};
    for (const char* sub : {"/home", "/tmp", "/cache", "/config"}) ::mkdir((s.rwDir + sub).c_str(), 0700);
    std::vector<char*> argv, envp;
    for (const auto& a : s.argv) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    for (auto& e : envs) envp.push_back(e.data());
    envp.push_back(nullptr);

    int llFd = -1;
    std::vector<int> pathFds;
    std::vector<uint64_t> pathAcc;
    uint64_t handled = 0;
    const int abi = sb_detail::llAbi();
    if (s.mode != SandboxMode::Off && abi > 0) {
        handled = sb_detail::llHandled(abi);
        landlock_ruleset_attr attr{};
        attr.handled_access_fs = handled;
        llFd = int(::syscall(SYS_landlock_create_ruleset, &attr, sizeof attr, 0));
        const uint64_t ro = (1ull << 0) | (1ull << 2) | (1ull << 3);   // EXECUTE | READ_FILE | READ_DIR
        // Directory-only rights (READ_DIR, MAKE_*, REMOVE_*, REFER) on a file object make landlock_add_rule return EINVAL:
        // the rights mask is narrowed by object type.
        constexpr uint64_t kFileRights = (1ull << 0) | (1ull << 1) | (1ull << 2) | (1ull << 14);   // EXECUTE|WRITE_FILE|READ_FILE|TRUNCATE
        auto addPath = [&](const std::string& p, uint64_t acc) {
            const int fd = ::open(p.c_str(), O_PATH | O_CLOEXEC);
            if (fd < 0) return;
            struct stat st{};
            if (::fstat(fd, &st) != 0) { ::close(fd); return; }
            if (!S_ISDIR(st.st_mode)) acc &= kFileRights;
            pathFds.push_back(fd);
            pathAcc.push_back(acc & handled);
        };
        auto addRo = [&](const std::string& p) { addPath(p, ro); };
        for (const char* p : {"/usr", "/lib", "/lib64", "/lib32", "/bin", "/sbin", "/opt", "/proc", "/sys", "/var/cache/fontconfig",
                              "/var/lib/fontconfig", "/run/systemd/resolve",
                              "/var/spool/libreoffice"})   // shared extension cache (read-only; without it soffice crashes with DeploymentException)
            addRo(p);
        // /etc: everything read-only except the telsiz keys and the like (fonts, ld.so, libreoffice configuration)
        if (DIR* d = ::opendir("/etc")) {
            while (const dirent* e = ::readdir(d)) {
                const std::string n = e->d_name;
                if (n == "." || n == "..") continue;
                bool deny = false;
                for (const auto& x : s.denyEtc) deny = deny || n == x;
                if (n == "ssl") deny = true;   // private keys may be here
                if (!deny) addRo("/etc/" + n);
            }
            ::closedir(d);
        }
        for (const auto& p : s.roPaths) addRo(p);
        // /dev: only null/urandom/zero/random/shm are readable/writable
        for (const char* p : {"/dev/null", "/dev/zero", "/dev/urandom", "/dev/random", "/dev/shm"})
            addPath(p, (1ull << 1) | (1ull << 2) | (1ull << 3));   // WRITE_FILE | READ_FILE | READ_DIR
        // soffice.bin ignores TMPDIR and binds a /tmp/OSL_PIPE_* Unix socket (verified with strace); only the right to
        // create/remove sockets is given: files in /tmp cannot be read or written.
        addPath("/tmp", (1ull << 5) | (1ull << 9));   // REMOVE_FILE | MAKE_SOCK
        addPath(s.rwDir, ~0ull);   // job directory: full rights (the only writable place)
    }

    int sp[2] = {-1, -1};
    if (::pipe2(sp, O_CLOEXEC) != 0) { out.spawnFailed = true; out.err = "pipe"; return out; }
    const bool req = s.mode == SandboxMode::Require;
    const bool useSandbox = s.mode != SandboxMode::Off;

    const pid_t pid = ::fork();
    if (pid < 0) {
        out.spawnFailed = true;
        out.err = std::string("fork: ") + std::strerror(errno);
        ::close(sp[0]); ::close(sp[1]);
        return out;
    }
    if (pid == 0) {
        // ---- child: async-signal-safe only
        auto note = [&](char c) { ssize_t r = ::write(sp[1], &c, 1); (void)r; };
        ::setsid();
        {   // a kernel OOM should pick the conversion tree first (can be raised without privileges; inherited by grandchildren)
            const int oa = ::open("/proc/self/oom_score_adj", O_WRONLY | O_CLOEXEC);
            if (oa >= 0) { ssize_t r = ::write(oa, "1000", 4); (void)r; ::close(oa); }
        }
        if (::nice(15) < 0) { /* not important */ }   // do not starve voice/video delivery (conversion is background work)
        const int nul = ::open("/dev/null", O_RDONLY);
        if (nul >= 0) { ::dup2(nul, 0); if (nul > 2) ::close(nul); }
        const int lg = ::open(s.logPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
        if (lg >= 0) { ::dup2(lg, 1); ::dup2(lg, 2); if (lg > 2) ::close(lg); }
        if (::chdir(s.rwDir.c_str()) != 0) { note('C'); ::_exit(126); }
        rlimit rl{};
        rl.rlim_cur = rl.rlim_max = rlim_t(s.timeoutSec + 15);
        ::setrlimit(RLIMIT_CPU, &rl);
        rl.rlim_cur = rl.rlim_max = rlim_t(s.fsizeBytes);
        ::setrlimit(RLIMIT_FSIZE, &rl);
        rl.rlim_cur = rl.rlim_max = 2048;
        ::setrlimit(RLIMIT_NOFILE, &rl);
        rl.rlim_cur = rl.rlim_max = 0;
        ::setrlimit(RLIMIT_CORE, &rl);
        if (s.asBytes) { rl.rlim_cur = rl.rlim_max = rlim_t(s.asBytes); ::setrlimit(RLIMIT_AS, &rl); }
        if (useSandbox) {
            bool llOk = false;
            if (llFd >= 0) {
                llOk = true;
                for (size_t i = 0; i < pathFds.size(); ++i) {
                    landlock_path_beneath_attr pb{};
                    pb.allowed_access = pathAcc[i];
                    pb.parent_fd = pathFds[i];
                    if (::syscall(SYS_landlock_add_rule, llFd, 1 /*LANDLOCK_RULE_PATH_BENEATH*/, &pb, 0) != 0) { /* skip if the path is missing or unsuitable */ }
                }
                if (::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0 || ::syscall(SYS_landlock_restrict_self, llFd, 0) != 0) llOk = false;
            }
            if (!llOk) { note('L'); if (req) ::_exit(126); }
            if (!sb_detail::installNetFilter()) { note('S'); if (req) ::_exit(126); }
        }
        ::execvpe(argv[0], argv.data(), envp.data());
        note('E');
        ::_exit(127);
    }
    // ---- ebeveyn
    ::close(sp[1]);
    for (int fd : pathFds) ::close(fd);
    if (llFd >= 0) ::close(llFd);
    pgidSlot.store(int(pid));
    out.pid = int(pid);
    out.landlockAbi = abi;
    const auto t0 = std::chrono::steady_clock::now();
    const auto deadline = t0 + std::chrono::seconds(s.timeoutSec);
    int status = 0;
    for (;;) {
        const pid_t w = ::waitpid(pid, &status, WNOHANG);
        if (w == pid) break;
        if (w < 0 && errno != EINTR) { status = 0; break; }
        uint64_t rss = 0, vm = 0;
        sb_detail::sessionMem(int(pid), rss, vm);
        out.peakRssBytes = std::max(out.peakRssBytes, rss);
        out.peakVmBytes = std::max(out.peakVmBytes, vm);
        const bool overMem = s.rssBudgetBytes && rss > s.rssBudgetBytes;
        const bool late = std::chrono::steady_clock::now() >= deadline;
        if (late || overMem || cancel.load()) {
            out.timedOut = late;
            out.memExceeded = !late && overMem;
            out.cancelled = !late && !overMem;
            ::kill(-pid, SIGKILL);
            ::kill(pid, SIGKILL);
            while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
    }
    pgidSlot.store(0);
    out.durationMs = uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
    ::kill(-pid, SIGKILL);   // so that no grandchildren (soffice.bin) are left
    char c;
    bool llFail = false, seFail = false, execFail = false;
    while (::read(sp[0], &c, 1) == 1) {
        if (c == 'L') llFail = true;
        else if (c == 'S') seFail = true;
        else if (c == 'E' || c == 'C') execFail = true;
    }
    ::close(sp[0]);
    out.landlockApplied = useSandbox && llFd >= 0 && !llFail;
    out.seccompApplied = useSandbox && !seFail;
    if (execFail) { out.spawnFailed = true; out.err = "could not run the program"; }
    if (WIFEXITED(status)) out.exitCode = WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) out.signal = WTERMSIG(status);
    if (req && (llFail || seFail || (useSandbox && llFd < 0))) out.err = "isolation could not be set up (require)";
    return out;
}

}  // namespace convert
