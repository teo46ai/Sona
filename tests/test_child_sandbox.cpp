// ChildSandbox (server/src/convert/ChildSandbox.h) real kernel test — Linux ONLY, no privilege needed.
// Without Landlock/seccomp the related checks are reported as "skipped" (not success, not an error either).
#include "convert/ChildSandbox.h"

#include <chrono>
#include <csignal>
#include <cstdio>
#include <fstream>

static int g_fail = 0, g_skip = 0;
#define CHECK(c) do { if (!(c)) { std::printf("BAŞARISIZ %s:%d: %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

using namespace convert;

static std::string mk(const char* tpl) {
    std::string t = tpl;
    char* r = ::mkdtemp(t.data());
    return r ? std::string(r) : std::string();
}

static RunOut run(const std::string& rw, std::vector<std::string> argv, int timeout = 20, SandboxMode m = SandboxMode::Auto,
                  uint64_t as = 0, uint64_t fsize = 64ull << 20, const std::atomic<bool>* cancel = nullptr) {
    static std::atomic<bool> never{false};
    std::atomic<int> pg{0};
    RunSpec s;
    s.argv = std::move(argv);
    s.rwDir = rw;
    s.logPath = rw + "/run.log";
    s.timeoutSec = timeout;
    s.mode = m;
    s.asBytes = as;
    s.fsizeBytes = fsize;
    return runChild(s, pg, cancel ? *cancel : never);
}

int main() {
    const SandboxCaps caps = probeSandboxCaps();
    std::printf("yetenek: %s\n", caps.text().c_str());
    const std::string rw = mk("/tmp/sona-sbx-rw-XXXXXX"), outside = mk("/tmp/sona-sbx-out-XXXXXX");
    CHECK(!rw.empty() && !outside.empty());
    { std::ofstream(outside + "/secret.txt") << "gizli"; }

    // 1) normal run + writing into the work directory
    auto r = run(rw, {"/bin/sh", "-c", "echo merhaba > cikti.txt && cat cikti.txt"});
    CHECK(r.exitCode == 0 && !r.spawnFailed);
    { std::ifstream f(rw + "/cikti.txt"); std::string l; std::getline(f, l); CHECK(l == "merhaba"); }
    std::printf("  landlock applied=%d seccomp applied=%d\n", r.landlockApplied, r.seccompApplied);

    // 2) timeout: the tree is killed (grandchild included), returns fast
    {
        const auto t0 = std::chrono::steady_clock::now();
        r = run(rw, {"/bin/sh", "-c", "sleep 60 & sleep 60; wait"}, 1);
        const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        CHECK(r.timedOut && sec < 5.0);
        // no grandchild left: no sleep 60 in the same session
        CHECK(::system("! pgrep -x sleep >/dev/null") == 0);   // -x: full name (do not match our own command line)
    }
    // 3) cancel flag
    {
        std::atomic<bool> c{false};
        std::thread t([&] { std::this_thread::sleep_for(std::chrono::milliseconds(300)); c = true; });
        const auto t0 = std::chrono::steady_clock::now();
        r = run(rw, {"/bin/sleep", "30"}, 30, SandboxMode::Auto, 0, 64ull << 20, &c);
        t.join();
        CHECK(r.cancelled && std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < 5.0);
    }
    // 4) FSIZE: disk quota
    r = run(rw, {"/bin/sh", "-c", "dd if=/dev/zero of=big bs=1M count=100 2>/dev/null"}, 20, SandboxMode::Auto, 0, 8ull << 20);
    CHECK(r.exitCode != 0 || r.signal != 0);
    // 5) olmayan program
    r = run(rw, {"/nonexistent/prog"});
    CHECK(r.spawnFailed);
    // 6) clean environment: HOME/TMPDIR in the work directory
    r = run(rw, {"/bin/sh", "-c", "test \"$HOME\" = \"" + rw + "/home\" && test \"$TMPDIR\" = \"" + rw + "/tmp\" && test -z \"$SECRET_ENV_X\""});
    CHECK(r.exitCode == 0);

    if (caps.landlockAbi > 0) {
        // 7) CANNOT READ outside the work directory (imitating data directory/key)
        r = run(rw, {"/bin/cat", outside + "/secret.txt"});
        CHECK(r.exitCode != 0 && r.landlockApplied);
        // 8) CANNOT WRITE outside the work directory
        r = run(rw, {"/bin/sh", "-c", "echo x > " + outside + "/yaz.txt"});
        CHECK(r.exitCode != 0);
        CHECK(!std::ifstream(outside + "/yaz.txt").good());
        // 9) /etc/telsiz unreachable (if present); /etc/passwd readable (/etc is read only for font/ld.so paths)
        r = run(rw, {"/bin/cat", "/etc/passwd"});
        CHECK(r.exitCode == 0);
        // 10) deleting/creating files in the work directory is free, no way up to the parent directory
        r = run(rw, {"/bin/sh", "-c", "mkdir -p a/b && rm -r a && cat ../" + outside.substr(outside.rfind('/') + 1) + "/secret.txt"});
        CHECK(r.exitCode != 0);
    } else { std::printf("  SKIPPED: no landlock (file system isolation not tested)\n"); ++g_skip; }

    if (caps.seccompNet) {
        // 11) AF_INET/AF_INET6 sockets cannot be opened; AF_UNIX free
        r = run(rw, {"/usr/bin/python3", "-c", "import socket,sys\ntry:\n socket.socket(socket.AF_INET); sys.exit(0)\nexcept OSError: sys.exit(7)"});
        CHECK(r.exitCode == 7);
        r = run(rw, {"/usr/bin/python3", "-c", "import socket,sys\ntry:\n socket.socket(socket.AF_INET6); sys.exit(0)\nexcept OSError: sys.exit(7)"});
        CHECK(r.exitCode == 7);
        r = run(rw, {"/usr/bin/python3", "-c", "import socket\na,b=socket.socketpair(socket.AF_UNIX); a.send(b'x'); assert b.recv(1)==b'x'"});
        CHECK(r.exitCode == 0);
        // No restriction in off mode (control: shows the isolation really comes from this layer)
        r = run(rw, {"/usr/bin/python3", "-c", "import socket,sys\ntry:\n socket.socket(socket.AF_INET); sys.exit(0)\nexcept OSError: sys.exit(7)"}, 20, SandboxMode::Off);
        CHECK(r.exitCode == 0);
    } else { std::printf("  ATLANDI: seccomp (bu mimaride)\n"); ++g_skip; }

    // 12) memory limit (RLIMIT_AS)
    r = run(rw, {"/usr/bin/python3", "-c", "x = bytearray(1500*1024*1024); print(len(x))"}, 20, SandboxMode::Auto, 700ull << 20);
    CHECK(r.exitCode != 0);

    // 14) 16.3: death by signal is reported separately (SIGABRT); 128+6 = 134 in a shell wrapper (like the soffice script)
    r = run(rw, {"/bin/sh", "-c", "kill -ABRT $$"});
    CHECK(r.signal == SIGABRT && r.exitCode == -1);
    r = run(rw, {"/bin/sh", "-c", "/bin/sh -c 'kill -ABRT $$'; exit $?"});
    CHECK(r.signal == 0 && r.exitCode == 134);
    CHECK(r.pid > 0 && r.landlockAbi == caps.landlockAbi);

    // 15) 16.3: physical memory budget — when total RSS is exceeded the tree is killed, returns fast; peak RSS/VM reported
    {
        RunSpec s;
        s.argv = {"/usr/bin/python3", "-c", "import time\nb = b'x' * (400 << 20)\ntime.sleep(20)"};
        s.rwDir = rw;
        s.logPath = rw + "/run.log";
        s.timeoutSec = 30;
        s.rssBudgetBytes = 150ull << 20;
        std::atomic<int> pg{0};
        std::atomic<bool> never{false};
        const auto t0 = std::chrono::steady_clock::now();
        r = runChild(s, pg, never);
        const double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("  memory budget: exceeded=%d peak RSS %llu MB, peak VM %llu MB, %.1f s\n", int(r.memExceeded),
                    (unsigned long long)(r.peakRssBytes >> 20), (unsigned long long)(r.peakVmBytes >> 20), dt);
        CHECK(r.memExceeded && !r.timedOut && !r.cancelled);
        CHECK(r.peakRssBytes > (150ull << 20) && r.peakVmBytes >= r.peakRssBytes / 2);
        CHECK(dt < 10);
        CHECK(::system("! pgrep -f \"[t]ime.sleep.20.\" >/dev/null") == 0);   // no orphan left
        // A job within budget is not killed
        s.argv = {"/usr/bin/python3", "-c", "b = b'x' * (40 << 20)"};
        r = runChild(s, pg, never);
        CHECK(r.exitCode == 0 && !r.memExceeded && r.peakRssBytes > 0);
    }

    // 16) 16.3: the child tree is chosen first on kernel OOM (oom_score_adj inherited)
    r = run(rw, {"/bin/sh", "-c", "cat /proc/self/oom_score_adj > oom.txt"});
    { std::ifstream f(rw + "/oom.txt"); std::string l; std::getline(f, l); CHECK(r.exitCode == 0 && l == "1000"); }

    // 13) Require: refused if isolation cannot be set up (no landlock); runs normally if it can
    r = run(rw, {"/bin/true"}, 20, SandboxMode::Require);
    if (caps.landlockAbi > 0 && caps.seccompNet) CHECK(r.exitCode == 0 && r.err.empty());
    else CHECK(!r.err.empty() || r.exitCode != 0);

    const std::string clean = "rm -rf " + rw + " " + outside;
    (void)!::system(clean.c_str());
    if (g_fail) { std::printf("%d CHECKS FAILED\n", g_fail); return 1; }
    std::printf("ALL CHILD SANDBOX TESTS PASSED (skipped: %d)\n", g_skip);
    return 0;
}
