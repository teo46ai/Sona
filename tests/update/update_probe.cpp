// Update core probe (test_update_core). The trust key is given on the command line: TrustRoot is not used.
//   semver <a> <b> | path <p>
//   check <id> <pubhex> <manifest> <sig> <platform> <version> <sequence> <seen> <failed> <beta> <manual> <now>
//   extract <id> <pubhex> <manifest> <sig> <zip> <target>
#include "update/Manifest.h"
#include "update/Package.h"
#include "update/UpdatePolicy.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace sona::update;

static std::vector<TrustedKey> trust(const std::string& id, const std::string& hex) {
    if (hex.size() != 128) return {};
    TrustedKey k;
    k.id = id;
    for (size_t i = 0; i < 64; ++i) k.key[i] = uint8_t(std::stoul(hex.substr(i * 2, 2), nullptr, 16));
    return {k};
}

static int run(const std::vector<std::string>& a) {
    if (a.size() == 3 && a[0] == "semver") {
        const auto x = SemVer::parse(a[1]), y = SemVer::parse(a[2]);
        if (!x || !y) std::puts("invalid");
        else std::printf("%d\n", SemVer::compare(*x, *y));
        return 0;
    }
    if (a.size() == 2 && a[0] == "path") {
        std::puts(safeRelativePath(a[1]) ? "1" : "0");
        return 0;
    }
    if (a.size() < 5) return 2;
    std::string raw, sig;
    if (!readSmallFile(utf8Path(a[3]), raw, 1 << 20) || !readSmallFile(utf8Path(a[4]), sig, 4096)) return 2;
    Manifest m;
    const auto err = verifyManifest(raw, sig, trust(a[1], a[2]), m);
    if (err != ManifestError::None) {
        std::printf("error %s\n", errorName(err));
        return 0;
    }
    if (a[0] == "check" && a.size() == 13) {
        Context c;
        c.platform = a[5];
        c.arch = "x64";
        c.currentVersion = a[6];
        c.currentSequence = std::stoull(a[7]);
        c.highestSeen = std::stoull(a[8]);
        c.failedSequence = std::stoull(a[9]);
        c.betaChannel = a[10] == "1";
        c.manual = a[11] == "1";
        c.now = std::stoll(a[12]);
        std::puts(verdictName(evaluate(m, c)));
        return 0;
    }
    if (a[0] == "extract" && a.size() == 7) {
        FileList list;
        auto e = checkPackageHash(utf8Path(a[5]), m);
        if (e == PackageError::None) e = extractPackage(utf8Path(a[5]), m, utf8Path(a[6]), list);
        std::puts(errorName(e));
        return 0;
    }
    return 2;
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {   // paths as UTF-8 (so they are not broken in the ANSI code page)
    std::vector<std::string> a;
    for (int i = 1; i < argc; ++i) {
        const auto u = std::filesystem::path(argv[i]).u8string();
        a.emplace_back(u.begin(), u.end());
    }
    return run(a);
}
#else
int main(int argc, char** argv) { return run({argv + 1, argv + argc}); }
#endif
