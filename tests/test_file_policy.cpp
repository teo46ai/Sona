// Download file policy (iteration 19, AUD-CLIENT-001/002). No network or disk.
#include "net/FilePolicy.h"

#include <QCoreApplication>
#include <cstdio>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("BAŞARISIZ %s:%d: %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

using namespace sona::filepolicy;

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);

    // ---- risky types
    for (const char* n : {"setup.exe", "SETUP.EXE", "a.bat", "a.cmd", "x.ps1", "x.vbs", "x.js", "x.hta", "k.lnk", "r.reg", "x.msi",
                          "a.jar", "a.scr", "a.com", "run.sh", "x.desktop", "x.AppImage", "belge.pdf.exe", "foto.png.exe",
                          "a.exe.", "a.exe ", "a.exe...", "C:\\Users\\x\\a.exe", "/tmp/a.sh", "x.url", "x.cpl", "x.dll"})
        CHECK(isRiskyFileName(QString::fromUtf8(n)));
    // ---- harmless types
    for (const char* n : {"foto.png", "foto.jpg", "belge.pdf", "notlar.txt", "video.mp4", "a.zip", "a.docx", "a.pptx", "adsız", "exe",
                          ".gitignore", "readme.md", "arsiv.7z", "ses.mp3", "a.exe.txt", "a.txtexe"})
        CHECK(!isRiskyFileName(QString::fromUtf8(n)));

    // ---- local file name
    CHECK(safeLocalFileName("CON") == "_CON");
    CHECK(safeLocalFileName("con.txt") == "_con.txt");
    CHECK(safeLocalFileName("NUL.tar.gz") == "_NUL.tar.gz");
    CHECK(safeLocalFileName("COM1") == "_COM1");
    CHECK(safeLocalFileName("lpt9.log") == "_lpt9.log");
    CHECK(safeLocalFileName("CONSOLE.txt") == "CONSOLE.txt");        // not CON
    CHECK(safeLocalFileName("a.txt:gizli") == "a.txt_gizli");         // no ADS
    CHECK(safeLocalFileName("..\\..\\x.txt") == "x.txt");
    CHECK(safeLocalFileName("/etc/passwd") == "passwd");
    CHECK(safeLocalFileName("adı.") == "adı");
    CHECK(safeLocalFileName("   ") == "dosya");
    CHECK(safeLocalFileName("") == "dosya");
    CHECK(safeLocalFileName("normal dosya (2).pdf") == "normal dosya (2).pdf");

    if (g_fail) { std::printf("%d checks failed\n", g_fail); return 1; }
    std::printf("ALL CHECKS PASSED\n");
    return 0;
}
