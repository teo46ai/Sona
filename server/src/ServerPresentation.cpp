// Presentation conversion (PPTX/ODP/PDF to slide images) through LibreOffice and poppler.
// Built only with -DSONA_ENABLE_PRESENTATION=ON; the default server has none of this.
#include "Server.h"
#include "convert/ChildSandbox.h"
#include "convert/PresentationCheck.h"

#include <sys/file.h>
#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>

namespace fs = std::filesystem;

namespace {
bool inPath(const char* exe) {
    const char* p = std::getenv("PATH");
    std::string paths = p ? p : "/usr/local/bin:/usr/bin:/bin";
    size_t start = 0;
    while (start <= paths.size()) {
        const size_t end = paths.find(':', start);
        const std::string dir = paths.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (!dir.empty() && ::access((dir + "/" + exe).c_str(), X_OK) == 0) return true;
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return false;
}

// Width and height from the JPEG header (SOFn marker)
bool jpegSize(const std::string& path, int& w, int& h) {
    std::ifstream in(path, std::ios::binary);
    unsigned char b[2];
    if (!in.read(reinterpret_cast<char*>(b), 2) || b[0] != 0xFF || b[1] != 0xD8) return false;
    while (in.read(reinterpret_cast<char*>(b), 2)) {
        if (b[0] != 0xFF) return false;
        const unsigned m = b[1];
        unsigned char l[2];
        if (!in.read(reinterpret_cast<char*>(l), 2)) return false;
        const int len = (l[0] << 8) | l[1];
        if ((m >= 0xC0 && m <= 0xCF) && m != 0xC4 && m != 0xC8 && m != 0xCC) {
            unsigned char d[5];
            if (!in.read(reinterpret_cast<char*>(d), 5)) return false;
            h = (d[1] << 8) | d[2];
            w = (d[3] << 8) | d[4];
            return true;
        }
        in.seekg(len - 2, std::ios::cur);
    }
    return false;
}
}  // namespace

namespace {
// Loggable piece of process output: control characters '.', line breaks ' | '
std::string cleanLog(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (char c : in) {
        if (c == '\n') out += " | ";
        else if (c == '\r' || c == '\t') out += ' ';
        else if (static_cast<unsigned char>(c) < 32) out += '.';
        else out += c;
    }
    return out;
}
// Installed LibreOffice version (versionrc; without running it). Diagnostics only; "bilinmiyor" if not found.
std::string libreOfficeVersion() {
    static const std::string v = [] {
        std::ifstream f("/usr/lib/libreoffice/program/versionrc");
        std::string line, build, prod;
        while (std::getline(f, line)) {
            if (line.rfind("buildid=", 0) == 0) build = line.substr(8);
            else if (line.rfind("UpdateID=", 0) == 0) {
                const std::string u = line.substr(9);   // LibreOffice_<ana>_<diller...>
                const size_t a = u.find('_'), b = a == std::string::npos ? a : u.find('_', a + 1);
                if (b != std::string::npos) prod = u.substr(0, b);
                for (char& ch : prod) if (ch == '_') ch = ' ';   // "LibreOffice_7" -> "LibreOffice 7"
            }
        }
        if (build.empty() && prod.empty()) return std::string("bilinmiyor");
        return prod + (prod.empty() ? "" : " ") + "build " + build;
    }();
    return v;
}
uint64_t physicalRamMb() {
    const long pages = ::sysconf(_SC_PHYS_PAGES), psz = ::sysconf(_SC_PAGE_SIZE);
    return pages > 0 && psz > 0 ? (uint64_t(pages) * uint64_t(psz)) >> 20 : 0;
}
}  // namespace

std::string Server::ProcDiag::summary() const {
    char b[512];
    std::snprintf(b, sizeof b,
                  "pid=%d çıkış=%d sinyal=%d%s süre=%llums zaman_aşımı=%d tepe_RSS=%lluMB/bütçe %lluMB%s tepe_VM=%lluMB/AS %lluMB "
                  "yalıtım: landlock ABI %d uygulandı=%d seccomp=%d",
                  pid, exitCode, effectiveSignal(), signal ? "" : (effectiveSignal() ? " (sarmalayıcı 128+n)" : ""),
                  (unsigned long long)durationMs, int(timedOut), (unsigned long long)peakRssMb,
                  (unsigned long long)rssBudgetMb, memExceeded ? " AŞILDI" : "", (unsigned long long)peakVmMb,
                  (unsigned long long)asMb, landlockAbi, int(landlock), int(seccomp));
    return b;
}

uint64_t Server::convertMemBudgetMb() const {
    if (cfg_.convertMemMb > 0) return uint64_t(cfg_.convertMemMb);
    const uint64_t ram = physicalRamMb();
    return std::clamp<uint64_t>(ram ? ram / 2 : 1024, 768, 4096);
}

int Server::runProcess(const std::vector<std::string>& argv, const std::string& dir, uint64_t asMb, uint64_t rssMb, ProcDiag& d) {
    convert::RunSpec s;
    s.argv = argv;
    s.rwDir = dir;
    s.logPath = dir + "/cocuk.log";
    s.timeoutSec = cfg_.convertTimeoutSec;
    s.asBytes = asMb << 20;
    s.rssBudgetBytes = rssMb << 20;
    s.mode = cfg_.convertSandbox == "off" ? convert::SandboxMode::Off
             : cfg_.convertSandbox == "require" ? convert::SandboxMode::Require : convert::SandboxMode::Auto;
    const convert::RunOut o = convert::runChild(s, convertPid_, convertCancel_);
    d = ProcDiag{};
    d.pid = o.pid;
    d.exitCode = o.exitCode;
    d.signal = o.signal;
    d.landlockAbi = o.landlockAbi;
    d.landlock = o.landlockApplied;
    d.seccomp = o.seccompApplied;
    d.timedOut = o.timedOut;
    d.memExceeded = o.memExceeded;
    d.peakRssMb = o.peakRssBytes >> 20;
    d.peakVmMb = o.peakVmBytes >> 20;
    d.durationMs = o.durationMs;
    d.asMb = asMb;
    d.rssBudgetMb = rssMb;
    d.err = o.err;
    {   // process output: first 512 bytes + last 6 KiB (a crash stack is at the end). Administrator log only; not file
        // content but LibreOffice/poppler messages. Bounded: the log cannot overflow.
        constexpr std::streamoff kHead = 512, kTail = 6144;
        std::ifstream f(s.logPath, std::ios::binary | std::ios::ate);
        const std::streamoff size = f ? std::streamoff(f.tellg()) : 0;
        std::string head(size_t(std::min(size, kHead)), '\0');
        f.seekg(0);
        f.read(head.data(), std::streamsize(head.size()));
        d.head = cleanLog(head);
        if (size > kHead) {
            const std::streamoff from = std::max(kHead, size - kTail);
            std::string tail(size_t(size - from), '\0');
            f.seekg(from);
            f.read(tail.data(), std::streamsize(tail.size()));
            d.tail = (from > kHead ? "…(" + std::to_string(from - kHead) + " bayt atlandı)… " : "") + cleanLog(tail);
        }
    }
    if (s.mode == convert::SandboxMode::Auto && !(o.landlockApplied && o.seccompApplied))
        logLine("  WARNING: conversion isolation is incomplete (landlock=%d seccomp=%d); convert_sandbox=require can make it mandatory",
                int(o.landlockApplied), int(o.seccompApplied));
    if (!o.err.empty()) return -3;
    if (o.spawnFailed) return -3;
    if (o.cancelled) return -4;
    if (o.timedOut) return -2;
    if (o.memExceeded) return -5;
    if (o.signal) return -1;
    return o.exitCode;
}

namespace {
// Lock across processes for conversion: if the service and `--convert-test` (sona-sunum-tani) run soffice at the same
// time each uses its own RSS budget (~1.9 GiB in production), exceeding the RAM of a 3.8 GiB VPS. flock: the kernel
// releases it when the process dies (no stale lock). If it cannot be opened (permission) we continue without it.
class ConvertLock {
public:
    ~ConvertLock() { if (fd_ >= 0) { ::flock(fd_, LOCK_UN); ::close(fd_); } }
    // Returns true: lock taken or the lock file cannot be used; false: cancelled (while waiting)
    bool acquire(const std::string& path, const std::atomic<bool>& cancel, const std::atomic<bool>& stopping, uint64_t docId) {
        fd_ = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        if (fd_ < 0) {
            logLine("  WARNING: could not open the conversion lock (%s): %s — continuing without it", path.c_str(), std::strerror(errno));
            return true;
        }
        bool logged = false;
        for (;;) {
            if (::flock(fd_, LOCK_EX | LOCK_NB) == 0) return true;
            if (errno != EWOULDBLOCK && errno != EINTR) {
                logLine("  WARNING: could not take the conversion lock: %s — continuing without it", std::strerror(errno));
                return true;
            }
            if (!logged) {
                logLine("  presentation #%llu: another conversion is running (service or sona-sunum-tani); waiting",
                        (unsigned long long)docId);
                logged = true;
            }
            if (cancel.load() || stopping.load()) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }

private:
    int fd_ = -1;
};
}  // namespace

Server::ConvertResult Server::runConversion(const ConvertJob& job) {
    ConvertResult res;
    std::error_code ec;
    ConvertLock lock;
    if (!lock.acquire(cfg_.convertLockPath.empty() ? cfg_.dataDir + "/convert.lock" : cfg_.convertLockPath, convertCancel_,
                      stopping_, job.docId)) {
        res.error = "Dönüştürme iptal edildi";
        return res;
    }
    // 1) pre-check (without decompressing): the user gets a CATEGORY, details only in the administrator log
    const convert::CheckResult chk = convert::checkPresentation(job.src, job.ext);
    if (chk.macros || chk.embedded)
        logLine("  presentation #%llu: %s%s (content is never executed, no network access)", (unsigned long long)job.docId,
                chk.macros ? "contains macros " : "", chk.embedded ? "contains embedded objects" : "");
    switch (chk.verdict) {
        case convert::Verdict::Ok: break;
        case convert::Verdict::Encrypted:
            res.error = "Sunum parolalı görünüyor; parolayı kaldırıp yeniden yükleyin";
            break;
        case convert::Verdict::Corrupt: res.error = "Dosya bozuk ya da eksik; PowerPoint'te açılıp yeniden kaydedilmeli"; break;
        case convert::Verdict::TooBig: res.error = "Sunum çok büyük ya da şüpheli (açılmış boyut/sıkıştırma oranı sınırı aşıldı)"; break;
        case convert::Verdict::Unsafe: res.error = "Dosya güvenli olmayan yol içeriyor; reddedildi"; break;
        case convert::Verdict::WrongType: res.error = "Dosya beklenen sunum biçiminde değil (uzantı ile içerik uyuşmuyor)"; break;
    }
    if (chk.verdict != convert::Verdict::Ok) {
        logLine("  presentation #%llu rejected: %s", (unsigned long long)job.docId, chk.detail.c_str());
        return res;
    }
    std::string pdf = job.src;
    if (job.ext != "pdf") {
        if (!inPath("soffice")) {
            res.error = "Sunucuda LibreOffice kurulu değil (yönetici: sudo apt install libreoffice-impress-nogui)";
            return res;
        }
        pdf = job.dir + "/kaynak.pdf";
        int rc = 0;
        ProcDiag d;
        const uint64_t memMb = convertMemBudgetMb();
        const auto diagLog = [&](const char* stage, int attempt) {
            logLine("  presentation #%llu: %s (attempt %d, version %s, convert_sandbox=%s): %s", (unsigned long long)job.docId,
                    stage, attempt + 1, libreOfficeVersion().c_str(), cfg_.convertSandbox.c_str(), d.summary().c_str());
            if (!d.err.empty()) logLine("  presentation #%llu: error: %s", (unsigned long long)job.docId, d.err.c_str());
            if (!d.head.empty()) logLine("  presentation #%llu: output head: %s", (unsigned long long)job.docId, d.head.c_str());
            if (!d.tail.empty()) logLine("  presentation #%llu: output tail: %s", (unsigned long long)job.docId, d.tail.c_str());
        };
        int attempt = 0;
        for (; attempt < 2; ++attempt) {
            rc = runProcess({"soffice", "-env:UserInstallation=file://" + job.dir + "/lo", "--headless", "--norestore",
                             "--nolockcheck", "--convert-to", "pdf:impress_pdf_Export", "--outdir", job.dir, job.src},
                            job.dir, uint64_t(cfg_.convertVmMb), memMb, d);
            if (stopping_ || fs::exists(pdf, ec)) break;
            // Retry only after a normal exit (first run that sets up a profile and quits: 0 or 81). Crash, memory, timeout
            // and isolation failures are not repeated (same result, twice the time).
            if (rc != 0 && rc != 81) break;
            diagLog("no PDF, retrying", attempt);
        }
        if (attempt == 2) attempt = 1;
        if (stopping_ || rc == -4) { res.error = "Dönüştürme iptal edildi"; return res; }
        const bool havePdf = fs::exists(pdf, ec);
        if (!havePdf || rc != 0) diagLog(havePdf ? "LibreOffice exited non-zero, PDF present" : "LibreOffice produced no PDF", attempt);
        else logLine("  presentation #%llu: LibreOffice produced a PDF: %s", (unsigned long long)job.docId, d.summary().c_str());
        if (rc == -2) {
            res.error = "Dönüştürme zaman aşımına uğradı (" + std::to_string(cfg_.convertTimeoutSec) + " sn); sunumu bölün ya da sadeleştirin";
            return res;
        }
        if (rc == -3) {
            res.error = d.err.find("yalıtım") != std::string::npos
                            ? "Sunucuda güvenli dönüştürme ortamı başlatılamadı (yönetici günlüğüne bakın)"
                            : "Sunucuda LibreOffice çalıştırılamadı (yönetici günlüğüne bakın)";
            return res;
        }
        // Memory: RSS budget exceeded or virtual space hit the AS limit. On an allocation failure LibreOffice sometimes
        // aborts (134/SIGABRT), sometimes exits 1 with "Please verify input parameters" (measured): no signal is required.
        const bool memHit = rc == -5 || (!havePdf && d.asMb && d.peakVmMb * 100 >= d.asMb * 95);
        if (memHit) {
            res.error = "Dönüştürme sunucunun bellek sınırına ulaştı (" + std::to_string(rc == -5 ? d.rssBudgetMb : d.asMb) +
                        " MB); görselleri küçültüp (sıkıştırıp) yeniden yükleyin ya da sunumu bölün";
            return res;
        }
        if (!havePdf) {
            if (d.effectiveSignal())
                res.error = "Dönüştürme motoru (LibreOffice) beklenmedik şekilde kapandı (sinyal " +
                            std::to_string(d.effectiveSignal()) + "); sunucu yöneticisi günlükte ayrıntıyı görebilir";
            else
                res.error = "LibreOffice PDF oluşturamadı (çıkış kodu " + std::to_string(rc) +
                            "); dosya açılamamış olabilir — PowerPoint'te açıp yeniden kaydetmeyi deneyin";
            return res;
        }
    }
    {   // PDF validation: signature + size
        std::ifstream f(pdf, std::ios::binary);
        char h[5] = {};
        f.read(h, 5);
        const uint64_t sz = uint64_t(fs::file_size(pdf, ec));
        if (std::string(h, size_t(f.gcount())) != "%PDF-" || sz < 64) {
            res.error = job.ext == "pdf" ? "PDF dosyası geçersiz" : "Dönüştürme geçersiz PDF üretti";
            return res;
        }
    }
    if (!inPath("pdftoppm")) {
        res.error = "Sunucuda poppler-utils kurulu değil (yönetici: sudo apt install poppler-utils)";
        return res;
    }
    // pdftoppm: reads/writes the job directory; the PDF source is copied there too (for PDF uploads it is already there)
    ProcDiag pd;
    const int prc = runProcess({"pdftoppm", "-jpeg", "-jpegopt", "quality=88", "-scale-to-x", "1920", "-scale-to-y", "-1", "-l", "300",
                                pdf, job.dir + "/s"}, job.dir, 2048, convertMemBudgetMb(), pd);
    if (prc != 0)
        logLine("  presentation #%llu: pdftoppm: %s%s%s", (unsigned long long)job.docId, pd.summary().c_str(),
                pd.tail.empty() ? (pd.head.empty() ? "" : " output: ") : " output tail: ", (pd.tail.empty() ? pd.head : pd.tail).c_str());
    if (prc == -2) { res.error = "Sayfa görüntüleri zaman aşımında üretilemedi"; return res; }
    if (prc == -5) { res.error = "Sayfa görüntüleri üretilirken sunucunun bellek sınırına ulaşıldı; sunumu bölün"; return res; }
    if (prc == -3) { res.error = "Sunucuda güvenli dönüştürme ortamı başlatılamadı (yönetici günlüğüne bakın)"; return res; }
    // s-1.jpg / s-01.jpg / s-001.jpg ... -> sort by page number
    std::vector<std::pair<int, std::string>> pages;
    for (const auto& ent : fs::directory_iterator(job.dir, ec)) {
        const std::string n = ent.path().filename().string();
        if (n.size() < 7 || n.rfind("s-", 0) != 0 || ent.path().extension() != ".jpg") continue;
        try { pages.emplace_back(std::stoi(n.substr(2)), ent.path().string()); } catch (...) {}
    }
    std::sort(pages.begin(), pages.end());
    if (stopping_ || pages.empty()) {
        res.error = "Sunumdan sayfa çıkarılamadı";
        logLine("  presentation #%llu: pdftoppm exit=%d, no pages", (unsigned long long)job.docId, prc);
        return res;
    }
    for (auto& [n, path] : pages) res.pages.push_back(path);
    // intermediate files: the LibreOffice profile and child log are not needed any more (disk)
    fs::remove_all(job.dir + "/lo", ec);
    fs::remove_all(job.dir + "/home", ec);
    fs::remove_all(job.dir + "/tmp", ec);
    fs::remove_all(job.dir + "/cache", ec);
    fs::remove_all(job.dir + "/config", ec);
    fs::remove(job.dir + "/cocuk.log", ec);
    res.ok = true;
    return res;
}

int Server::convertSelfTest(const std::string& path) {
    std::error_code ec;
    std::string ext = fs::path(path).extension().string();
    if (!ext.empty()) ext.erase(0, 1);
    for (char& ch : ext) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    if (ext != "pptx" && ext != "ppt" && ext != "odp" && ext != "pdf") {
        logLine("ERROR: supported extensions: pptx, ppt, odp, pdf");
        return 2;
    }
    const convert::SandboxCaps caps = convert::probeSandboxCaps();
    logLine("diag: %s | kernel isolation: %s | convert_sandbox=%s", libreOfficeVersion().c_str(), caps.text().c_str(),
            cfg_.convertSandbox.c_str());
    logLine("diag: physical RAM %llu MB, CPUs %ld | limits: RSS budget %llu MB, AS %d MB, timeout %d s, NOFILE 2048, "
            "FSIZE 512 MB, CORE 0, oom_score_adj 1000",
            (unsigned long long)physicalRamMb(), ::sysconf(_SC_NPROCESSORS_ONLN), (unsigned long long)convertMemBudgetMb(),
            cfg_.convertVmMb, cfg_.convertTimeoutSec);
    ConvertJob job;
    job.docId = 1;
    job.dir = actFilesDir() + "/1";
    job.ext = ext;
    job.src = job.dir + "/kaynak." + ext;
    fs::create_directories(job.dir, ec);
    fs::copy_file(path, job.src, ec);
    if (ec) { logLine("ERROR: could not copy file: %s", ec.message().c_str()); return 1; }
    const auto t0 = std::chrono::steady_clock::now();
    const ConvertResult r = runConversion(job);
    const double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (r.ok) logLine("diag RESULT: SUCCESS — %zu pages, %.1f s", r.pages.size(), dt);
    else logLine("diag RESULT: FAILED — message sent to the user: %s (%.1f s)", r.error.c_str(), dt);
    return r.ok ? 0 : 1;
}

void Server::actStartConvert() {
    if (converting_ || convertQueue_.empty() || stopping_) return;
    if (convertThread_.joinable()) convertThread_.join();   // the previous job finished (its result was processed)
    const ConvertJob job = convertQueue_.front();
    convertQueue_.pop_front();
    converting_ = true;
    const uint64_t session = actSession_;
    logLine("  converting presentation: #%llu", (unsigned long long)job.docId);
    convertThread_ = std::thread([this, job, session] {
        ConvertResult res = runConversion(job);
        if (stopping_) return;
        asio::post(io_, [this, job, session, res = std::move(res)]() mutable { actConverted(job, session, std::move(res)); });
    });
}

void Server::actConverted(const ConvertJob& job, uint64_t session, ConvertResult res) {
    converting_ = false;
    std::error_code ec;
    auto it = actDocs_.find(job.docId);
    if (session != actSession_ || it == actDocs_.end()) {   // the activity ended or the file was deleted
        fs::remove_all(job.dir, ec);
        actStartConvert();
        return;
    }
    ActDoc& d = it->second;
    if (res.ok) {
        int i = 0;
        for (const auto& path : res.pages) {
            const uint64_t bid = nextFileId_++;
            char name[32];
            std::snprintf(name, sizeof name, "slayt-%03d.jpg", ++i);
            actBlobs_[bid] = {path, name, uint64_t(fs::file_size(path, ec))};
            d.pages.push_back(bid);
        }
        jpegSize(res.pages.front(), d.width, d.height);
        d.status = "hazir";
        fs::remove(job.src, ec);                    // the source and intermediate PDF are not needed any more
        fs::remove(job.dir + "/kaynak.pdf", ec);
        logLine("  presentation ready: %s (%zu pages)", d.name.c_str(), d.pages.size());
    } else {
        d.status = "hata";
        d.error = res.error;
        logLine("  presentation conversion failed: %s — %s", d.name.c_str(), res.error.c_str());
    }
    actPublishDoc(d);
    actStartConvert();
}

