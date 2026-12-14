// ActivityRegistry scan/hash cost test (S-08).
// Verifies: no rescan/rehash without changes; a new package and a file change are
// detected quickly; only the changed file is hashed again.
#include "Activities.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

namespace fs = std::filesystem;

static int failures = 0;
static void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "[OK]  " : "[FAIL]", what);
    if (!ok) ++failures;
}

static void writeFile(const fs::path& p, const std::string& s) {
    fs::create_directories(p.parent_path());
    std::ofstream o(p, std::ios::binary | std::ios::trunc);
    o << s;
}

int main() {
    const fs::path root = fs::temp_directory_path() /
                          ("sona-act-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const fs::path act = root / "activities";
    const int kPkgs = 20, kFiles = 20;
    for (int p = 0; p < kPkgs; ++p) {
        fs::path d = act / ("p" + std::to_string(p));
        writeFile(d / "activity.conf", "name = P\nentry = main.qml\n");
        writeFile(d / "main.qml", "import QtQuick\nRectangle {}\n");
        for (int f = 0; f < kFiles; ++f) writeFile(d / ("f" + std::to_string(f) + ".bin"), std::string(1024, char('A' + f % 26)));
    }

    ActivityRegistry reg(act.string());
    const auto t0 = std::chrono::steady_clock::now();
    const auto& first = reg.packages(true);
    const auto ms0 = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    check(first.size() == size_t(kPkgs), "The first scan finds all packages");
    const size_t scans0 = reg.scanCount(), hashes0 = reg.hashCount();
    // Per package activity.conf + main.qml + 20 files = 22 files
    check(hashes0 == size_t(kPkgs) * (kFiles + 2), "Each file was hashed once in the first scan");
    std::printf("      ilk tarama: %lld ms, %zu hash\n", (long long)ms0, hashes0);

    // No change: act like 50 concurrent requests; scans/hashes must not grow.
    const auto t1 = std::chrono::steady_clock::now();
    for (int i = 0; i < 50; ++i) reg.packages(true);
    const auto ms1 = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t1).count();
    check(reg.scanCount() == scans0 && reg.hashCount() == hashes0, "No rescan/hash while nothing changed");
    check(ms1 < 500, "50 signature checks under 500 ms (shared cache)");
    std::printf("      50 istek: %lld ms, ek hash %zu\n", (long long)ms1, reg.hashCount() - hashes0);

    // New package: the signature change must be detected, only the new files hashed.
    writeFile(act / "newpkg" / "activity.conf", "name = Yeni\nentry = main.qml\n");
    writeFile(act / "newpkg" / "main.qml", "import QtQuick\nRectangle {}\n");
    std::this_thread::sleep_for(std::chrono::milliseconds(600));   // signature cache (500 ms)
    const auto& afterNew = reg.packages(true);
    check(afterNew.size() == size_t(kPkgs + 1), "A new package is detected without restart");
    check(reg.scanCount() == scans0 + 1, "A single scan for the new package");
    check(reg.hashCount() == hashes0 + 2, "Only the 2 files of the new package were hashed");

    // Single file change (written in place, folder mtime unchanged): the 5 s backup scan
    // catches it; the signature walk does not stat every file to see file contents.
    writeFile(act / "p0" / "f0.bin", std::string(1024, 'Z'));   // same size, different content
    std::this_thread::sleep_for(std::chrono::milliseconds(5100));
    reg.packages(true);
    check(reg.scanCount() == scans0 + 2, "A file change was detected by the fallback scan");
    check(reg.hashCount() == hashes0 + 3, "Only the changed file was rehashed");

#ifndef _WIN32
    // Edge case: content change with same size + same mtime (cp -p, rsync -t, tar -x, touch -d).
    // A size+mtime cache would use the old digest; ctime/inode cannot be rolled back by the user.
    {
        const fs::path f = act / "p1" / "f1.bin";
        const std::string oldSha = reg.packages(true).at("p1").file("f1.bin")->sha256;
        const auto mt = fs::last_write_time(f);
        writeFile(f, std::string(1024, 'Q'));          // same size, different content
        fs::last_write_time(f, mt);                     // mtime is restored
        std::this_thread::sleep_for(std::chrono::milliseconds(5100));   // 5 sn yedek tarama
        const std::string newSha = reg.packages(true).at("p1").file("f1.bin")->sha256;
        check(newSha != oldSha, "A content change with the same size and restored mtime was detected (ctime/inode)");
    }
#else
    std::printf("      (Windows: the ctime/inode edge case is meaningful only on the Linux server, skipped)\n");
#endif

    std::error_code ec;
    fs::remove_all(root, ec);
    std::printf(failures ? "TEST FAILED\n" : "TEST PASSED\n");
    return failures ? 1 : 0;
}
