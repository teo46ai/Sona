// Presentation pre-checker (server/src/convert/PresentationCheck.h): hermetic, ZIP bytes generated in the test.
#include "convert/PresentationCheck.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("BAŞARISIZ %s:%d: %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

using namespace convert;

struct Ent {
    std::string name;
    std::string data;
    uint32_t claimUnc = 0;     // 0 = real size; otherwise this value is written in the central directory (bomb imitation)
    uint16_t flags = 0;
    uint8_t host = 0;
    uint32_t extAttr = 0;
};

static void p16(std::string& s, uint16_t v) { s.push_back(char(v & 255)); s.push_back(char(v >> 8)); }
static void p32(std::string& s, uint32_t v) { p16(s, uint16_t(v & 0xFFFF)); p16(s, uint16_t(v >> 16)); }

static std::string buildZip(const std::vector<Ent>& es, uint16_t forcedCount = 0) {
    std::string out, cd;
    for (const auto& e : es) {
        const uint32_t off = uint32_t(out.size());
        p32(out, 0x04034b50u); p16(out, 20); p16(out, e.flags); p16(out, 0); p16(out, 0); p16(out, 0);
        p32(out, 0); p32(out, uint32_t(e.data.size())); p32(out, uint32_t(e.data.size()));
        p16(out, uint16_t(e.name.size())); p16(out, 0); out += e.name; out += e.data;
        p32(cd, 0x02014b50u); cd.push_back(20); cd.push_back(char(e.host)); p16(cd, 20); p16(cd, e.flags); p16(cd, 0); p16(cd, 0); p16(cd, 0);
        p32(cd, 0); p32(cd, uint32_t(e.data.size())); p32(cd, e.claimUnc ? e.claimUnc : uint32_t(e.data.size()));
        p16(cd, uint16_t(e.name.size())); p16(cd, 0); p16(cd, 0); p16(cd, 0); p16(cd, 0); p32(cd, e.extAttr); p32(cd, off); cd += e.name;
    }
    const uint32_t cdOff = uint32_t(out.size());
    out += cd;
    p32(out, 0x06054b50u); p16(out, 0); p16(out, 0);
    const uint16_t n = forcedCount ? forcedCount : uint16_t(es.size());
    p16(out, n); p16(out, n); p32(out, uint32_t(cd.size())); p32(out, cdOff); p16(out, 0);
    return out;
}

static std::string tmpDir() {
    auto d = std::filesystem::temp_directory_path() / "sona-pcheck";
    std::filesystem::create_directories(d);
    return d.string();
}
static CheckResult chk(const std::string& bytes, const std::string& ext) {
    const std::string p = tmpDir() + "/t." + ext;
    { std::ofstream f(p, std::ios::binary); f.write(bytes.data(), std::streamsize(bytes.size())); }
    auto r = checkPresentation(p, ext);
    std::filesystem::remove(p);
    return r;
}

int main() {
    const std::vector<Ent> good = {{"[Content_Types].xml", "<Types/>"}, {"ppt/presentation.xml", "<p/>"}, {"ppt/slides/slide1.xml", "<s/>"}};
    CHECK(chk(buildZip(good), "pptx").verdict == Verdict::Ok);

    auto with = [&](Ent e) { auto v = good; v.push_back(std::move(e)); return v; };
    CHECK(chk(buildZip(with({"../../evil.txt", "x"})), "pptx").verdict == Verdict::Unsafe);
    CHECK(chk(buildZip(with({"/etc/evil", "x"})), "pptx").verdict == Verdict::Unsafe);
    CHECK(chk(buildZip(with({"ppt\\..\\evil", "x"})), "pptx").verdict == Verdict::Unsafe);
    CHECK(chk(buildZip(with({"a/../../b", "x"})), "pptx").verdict == Verdict::Unsafe);
    CHECK(chk(buildZip(with({"C:evil", "x"})), "pptx").verdict == Verdict::Unsafe);
    CHECK(chk(buildZip(with({"ppt/link", "/etc/passwd", 0, 0, 3, (0120777u << 16)})), "pptx").verdict == Verdict::Unsafe);   // symbolic link
    CHECK(chk(buildZip(with({"ppt/enc.xml", "x", 0, 1})), "pptx").verdict == Verdict::Encrypted);                             // encrypted entry

    // ZIP bomb: the central directory claims 400 MB uncompressed, the file is a few hundred bytes
    {
        auto r = chk(buildZip(with({"ppt/media/huge.bin", "0", 250u << 20})), "pptx");   // under the single entry limit but the ratio is suspicious
        CHECK(r.verdict == Verdict::TooBig);
        r = chk(buildZip(with({"ppt/media/huge.bin", "0", 300u << 20})), "pptx");         // over the single entry limit
        CHECK(r.verdict == Verdict::TooBig);
        auto many = good;
        for (int i = 0; i < 3; ++i) many.push_back({"ppt/m/" + std::to_string(i), "0", 200u << 20});   // toplam 600 MB
        CHECK(chk(buildZip(many), "pptx").verdict == Verdict::TooBig);
    }
    // excessive number of entries
    {
        auto many = good;
        for (int i = 0; i < 6000; ++i) many.push_back({"ppt/x/" + std::to_string(i), ""});
        CHECK(chk(buildZip(many), "pptx").verdict == Verdict::TooBig);
    }
    // macro / embedded object: accept + flag
    {
        auto r = chk(buildZip(with({"ppt/vbaProject.bin", "VBA"})), "pptm");
        CHECK(r.verdict == Verdict::Ok && r.macros);
        r = chk(buildZip(with({"ppt/embeddings/oleObject1.bin", "x"})), "pptx");
        CHECK(r.verdict == Verdict::Ok && r.embedded);
    }
    // wrong format / broken / password protected
    CHECK(chk(buildZip({{"foo.txt", "x"}}), "pptx").verdict == Verdict::WrongType);        // no OOXML presentation structure
    CHECK(chk("bu bir sunum degil\n", "pptx").verdict == Verdict::WrongType);              // not a ZIP
    CHECK(chk(std::string("PK\x03\x04") + std::string(2000, 'x'), "pptx").verdict == Verdict::Corrupt);   // no EOCD
    {
        std::string z = buildZip(good);
        z.resize(z.size() - 10);   // truncated (EOCD broken)
        CHECK(chk(z, "pptx").verdict == Verdict::Corrupt);
        std::string z2 = buildZip(good);
        z2[z2.size() - 6] = char(0x7F);   // central directory size out of range
        CHECK(chk(z2, "pptx").verdict == Verdict::Corrupt);
    }
    CHECK(chk(std::string("\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8) + std::string(4096, '\0'), "pptx").verdict == Verdict::Encrypted);   // encrypted OOXML container
    CHECK(chk(std::string("\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8) + std::string(4096, '\0'), "ppt").verdict == Verdict::Ok);            // old binary format
    CHECK(chk("%PDF-1.7\n", "pdf").verdict == Verdict::Ok);
    CHECK(chk("MZ not a pdf", "pdf").verdict == Verdict::WrongType);
    CHECK(chk("", "pptx").verdict == Verdict::Corrupt);
    // ODP: mimetype entry
    CHECK(chk(buildZip({{"mimetype", "application/vnd.oasis.opendocument.presentation"}, {"content.xml", "<c/>"}}), "odp").verdict == Verdict::Ok);
    CHECK(chk(buildZip({{"content.xml", "<c/>"}}), "odp").verdict == Verdict::WrongType);

    // simple random fuzz: must not crash, result always defined
    {
        std::mt19937 rng(7);
        std::string base = buildZip(good);
        for (int i = 0; i < 3000; ++i) {
            std::string z = base;
            const int flips = 1 + int(rng() % 6);
            for (int k = 0; k < flips; ++k) z[rng() % z.size()] = char(rng());
            if (rng() % 5 == 0) z.resize(rng() % z.size());
            (void)chk(z, "pptx");
        }
        std::printf("fuzz 3000 transforms: no crash\n");
    }

    if (g_fail) { std::printf("%d CHECKS FAILED\n", g_fail); return 1; }
    std::printf("ALL PRESENTATION PRE-CHECK TESTS PASSED\n");
    return 0;
}
