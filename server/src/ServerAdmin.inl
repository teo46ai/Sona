// =============================================================================
//  Server administration panel — #included at the end of Server.cpp.
//  Security rules:
//   * Authorization lives ONLY on the server: Session::adminName/adminRole/adminEpoch. A client cannot claim to be an administrator.
//   * The administrator account is independent of the shared server password (admins.tsv, scrypt). There is NO default account/password.
//   * Passwords are verified on a separate thread; the network loop is not blocked. Growing delay on failures (IP + name).
//   * Authorization is rechecked on every request (account disabled/role/password changed ⇒ epoch ⇒ session revoked).
//   * Role check per operation; size, rate limit, input validation; every state-changing operation goes to the audit log.
//   * Private message content, file paths, raw commands, the TLS key and OS accounts are NOT available through this interface.
// =============================================================================
#include <sys/statvfs.h>

namespace {

constexpr const char* kServerVersionText = "2.12.0";          // same as main.cpp -v
const std::set<std::string> kAdminReadOnly = {"overview", "users.list", "bans.list", "rooms.list", "msgs.list", "files.list",
                                              "act.list", "settings.get", "audit.list", "admins.list"};
// trusted activities that can be toggled from the panel (old/untrusted packages cannot be enabled there)
const std::set<std::string> kTrustedActivities = {"cizim", "sunum"};

std::string argOf(const admin::Args& a, const char* k) {
    auto it = a.find(k);
    return it == a.end() ? std::string() : it->second;
}
uint64_t argU64(const admin::Args& a, const char* k, uint64_t def, uint64_t max = UINT64_MAX) {
    auto it = a.find(k);
    if (it == a.end() || it->second.empty() || it->second.size() > 18) return def;
    for (char c : it->second)
        if (c < '0' || c > '9') return def;
    return std::min<uint64_t>(std::stoull(it->second), max);
}
std::string clip(const std::string& s, size_t n) {
    if (s.size() <= n) return s;
    size_t k = n;
    while (k > 0 && (static_cast<unsigned char>(s[k]) & 0xC0) == 0x80) --k;   // do not cut inside a UTF-8 character
    return s.substr(0, k) + "…";
}

}  // namespace

// ----------------------------------------------------------------------------- yasaklar
void Server::loadBans() {
    bans_.clear();
    std::ifstream in(cfg_.dataDir + "/bans.tsv");
    for (std::string line; std::getline(in, line);) {
        const auto f = Storage::split(line, 7);
        if (f.size() < 7) continue;
        Ban b;
        b.lname = f[0]; b.name = f[1]; b.deviceHash = f[2]; b.by = f[3]; b.reason = f[4];
        try { b.untilMs = std::stoull(f[5]); b.createdMs = std::stoull(f[6]); } catch (...) { continue; }
        if (!b.lname.empty()) bans_[b.lname] = b;
    }
}

bool Server::saveBans() {
    std::string body;
    for (const auto& [k, b] : bans_)
        body += b.lname + '\t' + cleanField(b.name) + '\t' + b.deviceHash + '\t' + cleanField(b.by) + '\t' + cleanField(b.reason) + '\t' +
                std::to_string(b.untilMs) + '\t' + std::to_string(b.createdMs) + '\n';
    return Storage::atomicWrite(cfg_.dataDir + "/bans.tsv", body, true);
}

const Server::Ban* Server::activeBan(const std::string& lname, const std::string& devHash) {
    const uint64_t now = nowMs();
    bool changed = false;
    for (auto it = bans_.begin(); it != bans_.end();) {
        if (it->second.untilMs && it->second.untilMs <= now) { it = bans_.erase(it); changed = true; }
        else ++it;
    }
    if (changed) saveBans();
    auto it = bans_.find(lname);
    if (it != bans_.end()) return &it->second;
    if (!devHash.empty())
        for (const auto& [k, b] : bans_)
            if (!b.deviceHash.empty() && b.deviceHash == devHash) return &b;
    return nullptr;
}

// ----------------------------------------------------------------------------- session lifecycle
void Server::adminSendState(Session& s, const std::string& note) {
    proto::Writer w;
    w.u8(s.adminName.empty() ? 0 : 1);
    w.str(s.adminName);
    w.str(s.adminRole);
    w.str(note);
    s.send(proto::Msg::AdminState, w.buf);
}

void Server::adminLogout(Session& s, const char* why, bool notify) {
    if (s.adminName.empty()) { if (notify) adminSendState(s, why); return; }
    audit_.add(s.adminName, s.ip, "oturum.kapat", "", true, why);
    logLine("  admin session closed: %s (%s)", s.adminName.c_str(), why);
    s.adminName.clear();
    s.adminRole.clear();
    s.adminEpoch = 0;
    if (notify) adminSendState(s, why);
}

bool Server::adminStillValid(Session& s) {
    if (s.adminName.empty() || s.state != Session::State::Ready || s.fileConn) return false;
    adminStore_.refresh();   // disabling/deleting/password change through the CLI shows at once
    const admin::AdminAccount* acc = adminStore_.find(s.adminName);
    const bool tooOld = Clock::now() - s.adminSince > std::chrono::hours(12);
    if (!acc || acc->disabled || acc->epoch != s.adminEpoch || tooOld) {
        adminLogout(s, tooOld ? "oturum süresi doldu" : "yetki iptal edildi", true);
        return false;
    }
    s.adminRole = acc->role;
    return true;
}

void Server::adminSweep(Clock::time_point now) {
    if (now - adminSweepAt_ < std::chrono::seconds(5)) return;
    adminSweepAt_ = now;
    std::vector<std::shared_ptr<Session>> admins;
    for (const auto& s : sessions_)
        if (!s->adminName.empty()) admins.push_back(s);
    for (auto& s : admins) adminStillValid(*s);   // zero cost when there is no idle administrator
}

void Server::adminLoginMsg(const std::shared_ptr<Session>& sp, proto::Reader& r) {
    Session& s = *sp;
    std::string name = r.str();
    std::string pw = r.str();
    auto wipe = [&] { OPENSSL_cleanse(pw.data(), pw.size()); };
    if (!r.ok() || s.state != Session::State::Ready || s.fileConn) { wipe(); return; }
    if (!s.adminName.empty()) { wipe(); adminSendState(s); return; }
    if (name.empty() || name.size() > 64 || pw.empty() || pw.size() > admin::kMaxPassword) {
        wipe();
        adminSendState(s, "Yönetici adı ya da parola geçersiz");
        return;
    }
    const std::string ipKey = "ip:" + s.ipKey, userKey = "u:" + admin::lower(name);
    const int wait = std::max(adminLimiter_.blocked(ipKey), adminLimiter_.blocked(userKey));
    if (wait > 0) {
        wipe();
        audit_.add(admin::AuditLog::clean(name, 32), s.ip, "giris", "", false, "bekleme");
        adminSendState(s, "Çok fazla hatalı deneme. " + std::to_string(wait) + " sn sonra tekrar dene.");
        return;
    }
    if (adminBusy_.exchange(true)) { wipe(); adminSendState(s, "Sunucu meşgul, birkaç saniye sonra tekrar dene."); return; }
    adminStore_.refresh();
    const admin::AdminAccount* found = adminStore_.find(name);
    const bool has = found != nullptr;
    admin::AdminAccount copy = has ? *found : admin::AdminAccount{};
    if (adminWorker_.joinable()) adminWorker_.join();   // the previous job finished (adminBusy_ was false)
    adminWorker_ = std::thread([this, weak = std::weak_ptr<Session>(sp), copy, has, name, pw = std::move(pw)]() mutable {
        const bool ok = adminStore_.verify(has ? &copy : nullptr, pw);   // SLOW (~100 ms, 32 MB): outside the network loop
        OPENSSL_cleanse(pw.data(), pw.size());
        asio::post(io_, [this, weak, ok, copy, has, name] {
            adminBusy_ = false;
            auto sp = weak.lock();
            if (!sp || sp->state != Session::State::Ready) return;
            Session& s = *sp;
            const std::string ipKey = "ip:" + s.ipKey, userKey = "u:" + admin::lower(name);
            adminStore_.refresh();
            const admin::AdminAccount* cur = adminStore_.find(name);
            const bool still = ok && has && cur && !cur->disabled && cur->epoch == copy.epoch;   // refuse if revoked during verification
            if (!still) {
                adminLimiter_.fail(ipKey);
                adminLimiter_.fail(userKey);
                logLine("- %s failed admin sign-in (%.32s)", s.ip.c_str(), sanitize(name, false).c_str());
                audit_.add(admin::AuditLog::clean(name, 32), s.ip, "giris", "", false, "hatalı ad/parola");
                adminSendState(s, "Yönetici adı ya da parola yanlış");
                return;
            }
            adminLimiter_.ok(ipKey);
            adminLimiter_.ok(userKey);
            s.adminName = cur->name;
            s.adminRole = cur->role;
            s.adminEpoch = cur->epoch;
            s.adminSince = Clock::now();
            logLine("  admin sign-in: %s (%s) %s", cur->name.c_str(), cur->role.c_str(), s.ip.c_str());
            audit_.add(cur->name, s.ip, "giris", "", true, cur->role);
            adminSendState(s);
        });
    });
}

void Server::adminRequestMsg(Session& s, proto::Reader& r) {
    const uint32_t reqId = r.u32();
    const std::string op = r.str();
    const uint16_t n = r.u16();
    admin::Args args;
    if (!r.ok() || n > 24 || op.size() > 32) return;
    for (uint16_t i = 0; i < n; ++i) {
        std::string k = r.str(), v = r.str();
        if (!r.ok() || k.size() > 32 || v.size() > 4096) return;
        args[std::move(k)] = std::move(v);
    }
    auto reply = [&](const admin::Reply& rep) {
        proto::Writer w;
        w.u32(reqId);
        w.u8(rep.ok ? 1 : 0);
        w.str(rep.msg);
        w.u16(uint16_t(rep.cols.size()));
        for (const auto& c : rep.cols) w.str(c);
        const size_t rows = std::min<size_t>(rep.rows.size(), 2000);
        w.u32(uint32_t(rows));
        for (size_t i = 0; i < rows; ++i)
            for (size_t c = 0; c < rep.cols.size(); ++c) w.str(c < rep.rows[i].size() ? rep.rows[i][c] : std::string());
        s.send(proto::Msg::AdminResult, w.buf);
    };
    const auto now = Clock::now();
    s.adminTokens = std::min(30.0, s.adminTokens + std::chrono::duration<double>(now - s.adminRefill).count() * 10.0);
    s.adminRefill = now;
    if (s.adminTokens < 1.0) { reply(admin::Reply::fail("Çok hızlı istek")); return; }
    s.adminTokens -= 1.0;
    if (!adminStillValid(s)) { reply(admin::Reply::fail("Yönetici oturumu yok ya da iptal edildi")); return; }   // the server decides
    admin::Reply rep;
    try {
        rep = adminDispatch(s, op, args);
    } catch (const std::exception&) {
        rep = admin::Reply::fail("Geçersiz istek");
    }
    if (!kAdminReadOnly.count(op)) {
        std::string target = argOf(args, "name");
        if (target.empty()) target = argOf(args, "id");
        if (target.empty()) target = argOf(args, "channel");
        audit_.add(s.adminName, s.ip, op, target, rep.ok, rep.msg);
    }
    reply(rep);
}

// ----------------------------------------------------------------------------- helper operations
bool Server::adminDeleteChannelMessage(Session& s, uint32_t ch, uint64_t mid, std::string& err) {
    if (!channels_.count(ch)) { err = "Oda bulunamadı"; return false; }
    const std::string file = storage_.channelFile(ch);
    proto::ChatEntry e;
    if (!storage_.findEntry(file, mid, e)) { err = "Mesaj bulunamadı"; return false; }
    if (!storage_.markDeleted(file, mid)) { err = "Silme kaydı yazılamadı (disk)"; return false; }
    for (auto& h : history_[ch])
        if (h.messageId == mid) { h.deleted = 1; h.text.clear(); h.fileId = 0; h.fileName.clear(); h.fileSize = 0; }
    if (e.fileId) {
        auto fit = files_.find(e.fileId);
        if (fit != files_.end() && fit->second.dmA.empty()) {
            std::error_code ec;
            fs::remove(storage_.filePath(fit->first), ec);
            filesTotal_ -= fit->second.size;
            files_.erase(fit);
            storage_.saveFiles(files_);
            proto::Writer fw;
            fw.u64(e.fileId);
            broadcast(proto::Msg::FileRemoved, fw.buf);
        }
    }
    proto::Writer w;
    w.u32(ch); w.str(""); w.u64(mid); w.str(s.adminName.empty() ? std::string("yönetici") : "yönetici");
    broadcast(proto::Msg::MessageDeleted, w.buf);
    return true;
}

admin::Reply Server::adminOverview() {
    admin::Reply r;
    r.cols = {"key", "value"};
    auto add = [&](const char* k, const std::string& v) { r.rows.push_back({k, v}); };
    const auto now = Clock::now();
    add("server_name", serverDisplayName());
    add("version", kServerVersionText);
    add("protocol", std::to_string(proto::kProtocolVersion));
    add("uptime_s", std::to_string(std::chrono::duration_cast<std::chrono::seconds>(now - startedAt_).count()));
    add("users_online", std::to_string(users_.size()));
    add("accounts_total", std::to_string(accounts_.size()));
    add("rooms", std::to_string(channels_.size()));
    size_t voice = 0, streams = 0;
    for (const auto& [id, u] : users_) {
        voice += u->user.channelId != 0;
        streams += (u->user.flags & proto::FlagStreaming) != 0;
    }
    add("voice_users", std::to_string(voice));
    add("streams", std::to_string(streams));
    // CPU: since the previous call (first call: average since process start). Not computed while the panel is closed.
    {
        double ticks = 0;
        std::ifstream st("/proc/self/stat");
        std::string line;
        std::getline(st, line);
        const auto rp = line.rfind(')');
        if (rp != std::string::npos) {
            std::istringstream ss(line.substr(rp + 2));
            std::string tok;
            for (int i = 3; ss >> tok; ++i)
                if (i == 14 || i == 15) ticks += std::atof(tok.c_str());
        }
        const double hz = double(sysconf(_SC_CLK_TCK));
        const auto prevAt = cpuPrevAt_.time_since_epoch().count() == 0 ? startedAt_ : cpuPrevAt_;
        const double dt = std::chrono::duration<double>(now - prevAt).count();
        if (dt > 0.05 && hz > 0) add("cpu_pct", std::to_string(int((ticks - cpuPrevTicks_) / hz / dt * 1000 + 0.5) / 10.0).substr(0, 5));
        else add("cpu_pct", "");
        if (dt > 0.05) {
            add("udp_in_kbps", std::to_string(uint64_t(double(udpIn_ - cpuPrevUdpIn_) * 8 / 1000 / dt)));
            add("udp_out_kbps", std::to_string(uint64_t(double(udpOut_ - cpuPrevUdpOut_) * 8 / 1000 / dt)));
        }
        cpuPrevTicks_ = ticks; cpuPrevAt_ = now; cpuPrevUdpIn_ = udpIn_; cpuPrevUdpOut_ = udpOut_;
    }
    {
        std::ifstream st("/proc/self/status");
        for (std::string l; std::getline(st, l);)
            if (l.rfind("VmRSS:", 0) == 0) { add("rss_kb", std::to_string(std::atoll(l.c_str() + 6))); break; }
    }
    add("udp_in_total_bytes", std::to_string(udpIn_));
    add("udp_out_total_bytes", std::to_string(udpOut_));
    add("storage_backend", storage_.sqliteMode() ? "sqlite (deneysel)" : "dosya");
    add("files_count", std::to_string(files_.size()));
    add("files_bytes", std::to_string(filesTotal_));
    add("files_quota_bytes", std::to_string(cfg_.fileQuotaMb * 1024ull * 1024ull));
    struct statvfs sv {};
    if (::statvfs(cfg_.dataDir.c_str(), &sv) == 0) {
        add("disk_free_bytes", std::to_string(uint64_t(sv.f_bavail) * sv.f_frsize));
        add("disk_total_bytes", std::to_string(uint64_t(sv.f_blocks) * sv.f_frsize));
    }
    {
        std::string fp, notAfter, err;
        bool expired = false;
        if (tls::fingerprint(cfg_.tlsCert, fp, notAfter, expired, err)) {
            add("tls_not_after", notAfter);
            add("tls_expired", expired ? "1" : "0");
        } else add("tls_not_after", "");
    }
    add("activity_active", act_.active ? act_.name : std::string());
    add("convert_sandbox", cfg_.convertSandbox);
    return r;
}

namespace {
struct SettingDef {
    const char* key;
    const char* category;
    bool live;           // true: applied at once; false: written to the file, effective after a restart
    const char* kind;    // int | bool | str | secret | list | enum | ro
    long long lo, hi;
    const char* desc;
};
const SettingDef kSettings[] = {
    {"server_name", "Genel", true, "str", 1, 48, "Sunucu adı"},
    {"password", "Genel", true, "secret", 8, 64, "Sunucu ortak şifresi (yeni bağlantılar için; yönetici parolasından bağımsız)"},
    {"max_users", "Limitler", true, "int", 1, 1000, "Aynı anda en çok kullanıcı"},
    {"max_channels", "Limitler", true, "int", 1, 500, "En çok oda sayısı"},
    {"allow_channel_edit", "Odalar", true, "bool", 0, 1, "Kullanıcılar oda oluşturup düzenleyebilsin"},
    {"history_size", "Sohbet", true, "int", 0, 1000, "Bellekte tutulan ve ilk açılışta gönderilen mesaj sayısı"},
    {"max_file_mb", "Dosyalar", true, "int", 1, 102400, "Tek dosya üst sınırı (MB)"},
    {"file_quota_mb", "Dosyalar", true, "int", 1, 1048576, "Toplam dosya kotası (MB); aşılırsa en eski dosyalar silinir"},
    {"activities_allow", "Etkinlikler", true, "list", 0, 0, "Kullanıcılara sunulan etkinlikler (yalnız güvenilir: cizim, sunum)"},
#ifdef SONA_PRESENTATION
    {"convert_sandbox", "Sunum", true, "enum", 0, 0, "Sunum dönüştürme yalıtımı: auto | require"},
    {"convert_timeout", "Sunum", true, "int", 30, 900, "Sunum dönüştürme zaman aşımı (sn)"},
#endif
    {"stats_interval", "Günlük", true, "int", 1, 3600, "Durum satırı aralığı (sn)"},
    {"rekey_seconds", "Güvenlik", false, "int", 5, 604800, "UDP anahtar yenileme aralığı (sn) — yeniden başlatma gerekir"},
};
}  // namespace

admin::Reply Server::adminSettingsGet() {
    admin::Reply r;
    r.cols = {"key", "value", "category", "live", "kind", "desc", "lo", "hi"};
    for (const auto& d : kSettings) {
        std::string v;
        const std::string k = d.key;
        if (k == "server_name") v = serverDisplayName();
        else if (k == "password") v = cfg_.password.empty() ? "" : "(ayarlı)";
        else if (k == "max_users") v = std::to_string(cfg_.maxUsers);
        else if (k == "max_channels") v = std::to_string(cfg_.maxChannels);
        else if (k == "allow_channel_edit") v = cfg_.allowChannelEdit ? "1" : "0";
        else if (k == "history_size") v = std::to_string(cfg_.historySize);
        else if (k == "max_file_mb") v = std::to_string(cfg_.maxFileMb);
        else if (k == "file_quota_mb") v = std::to_string(cfg_.fileQuotaMb);
        else if (k == "activities_allow") { for (const auto& a : cfg_.activitiesAllow) v += (v.empty() ? "" : ",") + a; }
        else if (k == "convert_sandbox") v = cfg_.convertSandbox;
        else if (k == "convert_timeout") v = std::to_string(cfg_.convertTimeoutSec);
        else if (k == "stats_interval") v = std::to_string(cfg_.statsIntervalSec);
        else if (k == "rekey_seconds") v = std::to_string(cfg_.rekeySeconds);
        r.rows.push_back({d.key, v, d.category, d.live ? "1" : "0", d.kind, d.desc, std::to_string(d.lo), std::to_string(d.hi)});
    }
    // read-only information (cannot be changed)
    r.rows.push_back({"port", std::to_string(cfg_.port), "Sistem", "0", "ro", "TCP/UDP portu (yalnız dosyadan)", "0", "0"});
    r.rows.push_back({"storage", cfg_.storageBackend, "Sistem", "0", "ro", "Depolama arka ucu (geçiş yalnız terminalden)", "0", "0"});
    r.rows.push_back({"tls", "korumalı", "Sistem", "0", "ro", "TLS sertifika/anahtarı panelden görüntülenemez ve değiştirilemez", "0", "0"});
    return r;
}

admin::Reply Server::adminSettingsSet(Session& s, const admin::Args& a) {
    std::map<std::string, std::string> kv;
    for (const auto& [k, v] : a) {
        const SettingDef* def = nullptr;
        for (const auto& d : kSettings) if (k == d.key) def = &d;
        if (!def) { if (k == "confirm") continue; return admin::Reply::fail("Bilinmeyen ya da değiştirilemez ayar: " + clip(k, 24)); }
        std::string val = Config::trim(v);
        const std::string kind = def->kind;
        if (kind == "int") {
            if (val.empty() || val.size() > 9) return admin::Reply::fail(std::string("Geçersiz sayı: ") + k);
            for (char c : val) if (c < '0' || c > '9') return admin::Reply::fail(std::string("Geçersiz sayı: ") + k);
            const long long n = std::stoll(val);
            if (n < def->lo || n > def->hi) return admin::Reply::fail(std::string(k) + " " + std::to_string(def->lo) + "–" + std::to_string(def->hi) + " aralığında olmalı");
        } else if (kind == "bool") {
            if (val != "0" && val != "1") return admin::Reply::fail(std::string("Geçersiz değer: ") + k);
            val = val == "1" ? "true" : "false";
        } else if (kind == "str") {
            if (!validUtf8(val) || sanitize(val, false) != val || val.size() < size_t(def->lo) || val.size() > size_t(def->hi * 4))
                return admin::Reply::fail("Sunucu adı geçersiz (1–48 karakter)");
            if (val != cfg_.serverName)
                if (const std::string why = identity::check(val); !why.empty()) return admin::Reply::fail(why);
        } else if (kind == "secret") {
            if (val.size() < size_t(def->lo) || val.size() > size_t(def->hi) || val.find('#') != std::string::npos)
                return admin::Reply::fail("Sunucu şifresi 8–64 karakter olmalı ve # içermemeli");
            for (unsigned char c : val) if (c < 0x20 || c == 0x7f) return admin::Reply::fail("Şifre denetim karakteri içeremez");
        } else if (kind == "enum") {
            if (val != "auto" && val != "require") return admin::Reply::fail("Yalıtım 'auto' ya da 'require' olabilir ('off' panelden seçilemez)");
        } else if (kind == "list") {
            std::string norm;
            std::stringstream ss(val);
            for (std::string id; std::getline(ss, id, ',');) {
                id = Config::trim(id);
                if (id.empty()) continue;
                if (!activityTrusted(id))
                    return admin::Reply::fail("Panelden yalnız güvenilir etkinlikler açılabilir (cizim, sunum ya da panelden kurulan paketler): " + id);
                norm += (norm.empty() ? "" : ", ") + id;
            }
            val = norm;
        }
        kv[k] = val;
    }
    if (kv.empty()) return admin::Reply::fail("Değişiklik yok");
    std::string err;
    const std::string target = admin::configWriteTarget(cfg_.sourcePath, cfg_.overlayPath);
    if (!admin::updateConfigFile(target, kv, err))   // atomic; if it cannot be validated the file and memory do NOT change
        return admin::Reply::fail("Kaydedilemedi: " + err);
    Config fresh;   // effective values: server.conf, then panel.conf (just as at start)
    std::string lerr;
    fresh.load(cfg_.sourcePath, lerr);
    if (::access(cfg_.overlayPath.c_str(), F_OK) == 0 && !fresh.load(cfg_.overlayPath, lerr))
        return admin::Reply::fail("Kaydedildi ama yeniden okunamadı: " + lerr);
    std::string live, restart;
    for (const auto& [k, v] : kv) {
        const SettingDef* def = nullptr;
        for (const auto& d : kSettings) if (k == d.key) def = &d;
        if (!def->live) { restart += (restart.empty() ? "" : ", ") + k; continue; }
        live += (live.empty() ? "" : ", ") + k;
        if (k == "server_name") {
            cfg_.serverName = fresh.serverName;
            auto it = profiles_.find(proto::kServerIconName);
            if (it != profiles_.end()) { it->second.first = fresh.serverName; saveProfiles(); }
            broadcast(proto::Msg::ServerInfo, serverInfoPayload());
        }
        else if (k == "password") cfg_.password = fresh.password;
        else if (k == "max_users") cfg_.maxUsers = fresh.maxUsers;
        else if (k == "max_channels") cfg_.maxChannels = fresh.maxChannels;
        else if (k == "allow_channel_edit") cfg_.allowChannelEdit = fresh.allowChannelEdit;
        else if (k == "history_size") cfg_.historySize = fresh.historySize;
        else if (k == "max_file_mb") cfg_.maxFileMb = fresh.maxFileMb;
        else if (k == "file_quota_mb") { cfg_.fileQuotaMb = fresh.fileQuotaMb; enforceQuota(0); }
        else if (k == "activities_allow") cfg_.activitiesAllow = fresh.activitiesAllow;
        else if (k == "convert_sandbox") cfg_.convertSandbox = fresh.convertSandbox;
        else if (k == "convert_timeout") cfg_.convertTimeoutSec = fresh.convertTimeoutSec;
        else if (k == "stats_interval") cfg_.statsIntervalSec = fresh.statsIntervalSec;
    }
    (void)s;
    return admin::Reply::done((live.empty() ? "" : "Anında uygulandı: " + live + ". ") + (restart.empty() ? "" : "Yeniden başlatma gerekir: " + restart + "."));
}

// ----------------------------------------------------------------------------- operation dispatch
admin::Reply Server::adminDispatch(Session& s, const std::string& op, const admin::Args& a) {
    using admin::Reply;
    const bool owner = s.adminRole == "owner";
    // The role check is PER OPERATION and on the server. A moderator has an ALLOW LIST (the earlier deny list gave every
    // later operation to moderators by default). Every operation not listed is for 'owner' only.
    static const std::set<std::string> moderatorOps = {"overview", "users.list", "user.stopstream", "user.kick", "user.move",
                                                       "user.mute", "user.ban", "user.unban", "bans.list", "rooms.list", "msgs.list",
                                                       "msg.delete", "files.list", "act.list", "act.stop", "settings.get", "audit.list"};
    if (!owner && !moderatorOps.count(op)) return Reply::fail("Bu işlem için 'owner' yetkisi gerekir");
    auto targetSession = [&](Session*& t, std::string& lname) -> std::string {
        lname = lowerAscii(sanitize(argOf(a, "name"), false));
        if (lname.empty()) return "Kullanıcı adı gerekli";
        t = findUserByName(lname);
        if (lname == s.lname && t == &s) return "Kendi hesabın üzerinde işlem yapılamaz";
        if (t && !t->adminName.empty() && !owner) return "Yönetici oturumundaki kullanıcıya yalnız 'owner' işlem yapabilir";
        return {};
    };
    auto needConfirm = [&]() { return argOf(a, "confirm") == "1"; };

    if (op == "overview") return adminOverview();

    // ---- users
    if (op == "users.list") {
        const std::string q = lowerAscii(sanitize(argOf(a, "q"), false));
        const std::string sort = argOf(a, "sort");
        const size_t offset = size_t(argU64(a, "offset", 0, 100000)), limit = size_t(argU64(a, "limit", 100, 200));
        const std::string only = argOf(a, "filter");   // online | banned
        std::vector<const Account*> v;
        for (const auto& [l, acc] : accounts_) {
            if (!q.empty() && l.find(q) == std::string::npos) continue;
            if (only == "online" && !users_.count(acc.id)) continue;
            if (only == "banned" && !bans_.count(l)) continue;
            v.push_back(&acc);
        }
        std::sort(v.begin(), v.end(), [&](const Account* x, const Account* y) {
            if (sort == "seen") return x->lastSeenMs > y->lastSeenMs;
            if (sort == "created") return x->createdMs > y->createdMs;
            return lowerAscii(x->name) < lowerAscii(y->name);
        });
        Reply r;
        r.cols = {"name", "id", "online", "room", "created", "seen", "streaming", "muted", "banned", "role"};
        for (size_t i = offset; i < v.size() && r.rows.size() < limit; ++i) {
            const Account& acc = *v[i];
            const std::string l = lowerAscii(acc.name);
            auto uit = users_.find(acc.id);
            const Session* u = uit == users_.end() ? nullptr : uit->second.get();
            std::string room;
            if (u && u->user.channelId) { auto c = channels_.find(u->user.channelId); if (c != channels_.end()) room = c->second.name; }
            r.rows.push_back({acc.name, std::to_string(acc.id), u ? "1" : "0", room, std::to_string(acc.createdMs),
                              std::to_string(u ? nowMs() : acc.lastSeenMs), u && (u->user.flags & proto::FlagStreaming) ? "1" : "0",
                              u && u->serverMuted ? "1" : "0", bans_.count(l) ? "1" : "0",
                              u && !u->adminName.empty() ? "yönetici (" + u->adminRole + ")" : "kullanıcı"});
        }
        r.msg = "Toplam: " + std::to_string(v.size());
        return r;
    }
    if (op == "user.kick" || op == "user.move" || op == "user.mute" || op == "user.stopstream") {
        Session* t = nullptr;
        std::string l;
        if (const auto e = targetSession(t, l); !e.empty()) return Reply::fail(e);
        if (!t) return Reply::fail("Kullanıcı çevrimiçi değil");
        if (op == "user.kick") {
            sendError(*t, "Yönetici seni sunucudan çıkardı.");
            t->closeAfterFlush();
            return Reply::done(t->user.name + " çıkarıldı");
        }
        if (op == "user.move") {
            const uint32_t ch = uint32_t(argU64(a, "channel", 0, 0xFFFFFFFFull));
            if (!channels_.count(ch)) return Reply::fail("Oda bulunamadı");
            t->user.channelId = ch;
            broadcastUser(proto::Msg::UserUpdate, *t);
            return Reply::done(t->user.name + " → " + channels_[ch].name);
        }
        if (op == "user.mute") {
            const bool on = argOf(a, "on") != "0";
            t->serverMuted = on;
            if (on) t->user.flags |= proto::FlagMuted;
            broadcastUser(proto::Msg::UserUpdate, *t);
            sendError(*t, on ? "Yönetici seni susturdu." : "Yönetici susturmanı kaldırdı (kendi mikrofon düğmeni kullanabilirsin).");
            return Reply::done(t->user.name + (on ? " susturuldu" : " susturma kaldırıldı"));
        }
        if (!(t->user.flags & proto::FlagStreaming)) return Reply::fail("Kullanıcı yayın yapmıyor");
        stopStream(*t);
        return Reply::done(t->user.name + " yayını durduruldu");
    }
    if (op == "user.ban") {
        Session* t = nullptr;
        std::string l;
        if (const auto e = targetSession(t, l); !e.empty()) return Reply::fail(e);
        auto acc = accounts_.find(l);
        if (acc == accounts_.end()) return Reply::fail("Kayıtlı kullanıcı bulunamadı");
        const uint64_t minutes = argU64(a, "minutes", 0, 60ull * 24 * 365 * 10);
        Ban b;
        b.lname = l; b.name = acc->second.name; b.deviceHash = acc->second.deviceHash;
        b.by = s.adminName; b.reason = clip(sanitize(argOf(a, "reason"), false), 120);
        b.createdMs = nowMs();
        b.untilMs = minutes ? b.createdMs + minutes * 60000ull : 0;
        bans_[l] = b;
        if (!saveBans()) { bans_.erase(l); loadBans(); return Reply::fail("Yasak kaydedilemedi (disk)"); }
        if (t) { sendError(*t, "Bu sunucudan yasaklandın."); t->closeAfterFlush(); }
        return Reply::done(acc->second.name + (minutes ? " geçici yasaklandı" : " kalıcı yasaklandı"));
    }
    if (op == "user.unban") {
        const std::string l = lowerAscii(sanitize(argOf(a, "name"), false));
        if (!bans_.erase(l)) return Reply::fail("Bu kullanıcı yasaklı değil");
        if (!saveBans()) { loadBans(); return Reply::fail("Yasak kaldırma kaydedilemedi (disk)"); }
        return Reply::done("Yasak kaldırıldı");
    }
    if (op == "bans.list") {
        Reply r;
        r.cols = {"name", "until", "reason", "by", "created"};
        activeBan("", "");   // remove the expired ones
        for (const auto& [l, b] : bans_) r.rows.push_back({b.name, std::to_string(b.untilMs), b.reason, b.by, std::to_string(b.createdMs)});
        return r;
    }
    if (op == "user.delete" || op == "user.resetdevice" || op == "user.resetprofile") {
        Session* t = nullptr;
        std::string l;
        if (const auto e = targetSession(t, l); !e.empty()) return Reply::fail(e);
        auto acc = accounts_.find(l);
        if (acc == accounts_.end()) return Reply::fail("Kayıtlı kullanıcı bulunamadı");
        if (op == "user.resetdevice") {
            const std::string old = acc->second.deviceHash;
            acc->second.deviceHash.clear();
            if (!storage_.saveAccounts(accounts_)) { acc->second.deviceHash = old; return Reply::fail("Kaydedilemedi (disk)"); }
            return Reply::done("Cihaz bağı sıfırlandı; ad ilk bağlanan cihaza yeniden bağlanır");
        }
        if (op == "user.resetprofile") {
            auto p = profiles_.find(l);
            if (p == profiles_.end()) return Reply::done("Profil zaten boş");
            p->second.second = Profile{};
            std::error_code ec;
            for (uint8_t kind : {uint8_t(proto::ProfileAvatar), uint8_t(proto::ProfileBanner)}) fs::remove(storage_.profileImagePath(l, kind), ec);
            saveProfiles();
            if (t) { applyProfile(*t); broadcastUser(proto::Msg::UserUpdate, *t); }
            return Reply::done("Profil resmi ve arka planı sıfırlandı");
        }
        if (!needConfirm()) return Reply::fail("Onay gerekli");
        const std::string nm = acc->second.name;
        if (t) { sendError(*t, "Hesabın yönetici tarafından silindi."); t->close("account deleted"); }
        const Account backup = acc->second;
        accounts_.erase(acc);
        if (!storage_.saveAccounts(accounts_)) { accounts_[l] = backup; return Reply::fail("Hesap silinemedi (disk)"); }
        profiles_.erase(l);
        std::error_code ec;
        for (uint8_t kind : {uint8_t(proto::ProfileAvatar), uint8_t(proto::ProfileBanner)}) fs::remove(storage_.profileImagePath(l, kind), ec);
        saveProfiles();
        return Reply::done(nm + " hesabı silindi (eski mesajlar 'bilinmeyen' görünür)");
    }

    // ---- odalar
    if (op == "rooms.list") {
        Reply r;
        r.cols = {"id", "name", "color", "icon", "users"};
        for (const auto& [id, c] : channels_) {
            size_t n = 0;
            for (const auto& [uid, u] : users_) n += u->user.channelId == id;
            r.rows.push_back({std::to_string(id), c.name, std::to_string(c.color), c.icon, std::to_string(n)});
        }
        return r;
    }
    if (op == "room.create" || op == "room.update") {
        const std::string name = sanitize(argOf(a, "name"), false);
        uint32_t color = uint32_t(argU64(a, "color", 0, 0xFFFFFFFFull));
        const std::string icon = sanitize(argOf(a, "icon"), false);
        if (name.empty() || name.size() > proto::kMaxChannelName || !validUtf8(name)) return Reply::fail("Geçersiz oda adı");
        if (!validChannelIcon(icon)) return Reply::fail("Geçersiz oda simgesi");
        if (color) color |= 0xFF000000u;
        const uint32_t id = op == "room.update" ? uint32_t(argU64(a, "id", 0, 0xFFFFFFFFull)) : 0;
        if (op == "room.update" && !channels_.count(id)) return Reply::fail("Oda bulunamadı");
        if (op == "room.create" || name != channels_[id].name)
            if (const std::string why = identity::check(name); !why.empty()) return Reply::fail(why);
        for (const auto& [cid, c] : channels_)
            if (cid != id && lowerAscii(c.name) == lowerAscii(name)) return Reply::fail("Bu isimde bir oda zaten var");
        auto next = channels_;
        proto::Channel c = op == "room.update" ? next[id] : proto::Channel{};
        if (op == "room.create") {
            if (channels_.size() >= size_t(cfg_.maxChannels)) return Reply::fail("Oda sınırına ulaşıldı");
            c.id = nextChannelId_;
        }
        c.name = name; c.color = color; c.icon = icon;
        next[c.id] = c;
        if (!storage_.saveChannels(next)) return Reply::fail("Oda kaydedilemedi (disk)");   // no half-made room
        proto::Writer w;
        if (op == "room.create") {
            ++nextChannelId_;
            channels_[c.id] = c;
            history_[c.id] = {};
            w.channel(c);
            broadcast(proto::Msg::ChannelAdded, w.buf);
        } else {
            channels_[c.id] = c;
        }
        if (c.color || !c.icon.empty() || op == "room.update") {
            proto::Writer mw;
            mw.channelMeta(c);
            broadcast(proto::Msg::ChannelMeta, mw.buf);
        }
        if (op == "room.update") {   // broadcast a name change too (ChannelMeta carries the name)
            return Reply::done("Oda güncellendi");
        }
        return Reply::done("Oda oluşturuldu: " + name);
    }
    if (op == "room.delete") {
        const uint32_t id = uint32_t(argU64(a, "id", 0, 0xFFFFFFFFull));
        if (!channels_.count(id)) return Reply::fail("Oda bulunamadı");
        if (channels_.size() <= 1) return Reply::fail("Son oda silinemez");
        if (!needConfirm()) return Reply::fail("Onay gerekli");
        auto next = channels_;
        next.erase(id);
        if (!storage_.saveChannels(next)) return Reply::fail("Oda silinemedi (disk)");
        std::vector<std::shared_ptr<Session>> inRoom;
        for (auto& [uid, u] : users_) if (u->user.channelId == id) inRoom.push_back(u);
        for (auto& u : inRoom) { u->user.channelId = 0; broadcastUser(proto::Msg::UserUpdate, *u); }
        const std::string nm = channels_[id].name;
        channels_.erase(id);
        history_.erase(id);
        if (reads_.erase("c:" + std::to_string(id))) readsDirty_ = true;
        storage_.dropReads("c:" + std::to_string(id));
        proto::Writer w;
        w.u32(id);
        broadcast(proto::Msg::ChannelRemoved, w.buf);
        return Reply::done("Oda silindi: " + nm + " (üyeler sesten çıkarıldı; mesaj kaydı arşivde)");
    }

    // ---- messages (public rooms only; private message content is NOT available here)
    if (op == "msgs.list") {
        const uint32_t ch = uint32_t(argU64(a, "channel", 0, 0xFFFFFFFFull));
        if (!channels_.count(ch)) return Reply::fail("Oda bulunamadı");
        const uint64_t before = argU64(a, "before", 0);
        std::vector<proto::ChatEntry> list;
        bool more = false;
        if (before == 0) { const auto& h = history_[ch]; list.assign(h.begin(), h.end()); }
        else list = storage_.loadBefore(storage_.channelFile(ch), before, 100, more);
        if (list.size() > 100) list.erase(list.begin(), list.end() - 100);
        Reply r;
        r.cols = {"id", "user", "ts", "text", "file", "deleted"};
        for (auto it = list.rbegin(); it != list.rend(); ++it)
            r.rows.push_back({std::to_string(it->messageId), it->userName, std::to_string(it->timestampMs), clip(it->text, 200), it->fileName,
                              it->deleted ? "1" : "0"});
        return r;
    }
    if (op == "msg.delete") {
        std::string err;
        if (!adminDeleteChannelMessage(s, uint32_t(argU64(a, "channel", 0, 0xFFFFFFFFull)), argU64(a, "id", 0), err)) return Reply::fail(err);
        return Reply::done("Mesaj silindi");
    }
    if (op == "channel.clear") {
        const uint32_t ch = uint32_t(argU64(a, "channel", 0, 0xFFFFFFFFull));
        if (!channels_.count(ch)) return Reply::fail("Oda bulunamadı");
        if (!needConfirm()) return Reply::fail("Onay gerekli");
        std::vector<uint64_t> ids;
        for (const auto& e : history_[ch]) ids.push_back(e.messageId);
        storage_.removeChannelHistory(ch);
        history_[ch].clear();
        size_t files = 0;
        for (auto it = files_.begin(); it != files_.end();) {   // files of this room (private message files are not touched)
            if (it->second.channelId == ch && it->second.dmA.empty()) {
                std::error_code ec;
                fs::remove(storage_.filePath(it->first), ec);
                filesTotal_ -= it->second.size;
                proto::Writer fw;
                fw.u64(it->first);
                broadcast(proto::Msg::FileRemoved, fw.buf);
                it = files_.erase(it);
                ++files;
            } else ++it;
        }
        if (files) storage_.saveFiles(files_);
        for (uint64_t id : ids) { proto::Writer w; w.u32(ch); w.str(""); w.u64(id); w.str("yönetici"); broadcast(proto::Msg::MessageDeleted, w.buf); }
        return Reply::done("Oda geçmişi temizlendi (" + std::to_string(files) + " dosya silindi). Açık istemciler eski sayfaları yeniden bağlanınca bırakır.");
    }

    // ---- files (only the server's recorded files that are not private messages; the path is NOT taken from the client)
    if (op == "files.list") {
        const std::string q = lowerAscii(sanitize(argOf(a, "q"), false));
        const size_t offset = size_t(argU64(a, "offset", 0, 1000000)), limit = size_t(argU64(a, "limit", 100, 200));
        std::vector<const StoredFile*> v;
        uint64_t dmN = 0, dmBytes = 0;
        for (const auto& [id, f] : files_) {
            if (!f.dmA.empty()) { ++dmN; dmBytes += f.size; continue; }   // private message files are not listed
            if (!q.empty() && lowerAscii(f.name).find(q) == std::string::npos && lowerAscii(f.uploader).find(q) == std::string::npos) continue;
            v.push_back(&f);
        }
        std::sort(v.begin(), v.end(), [](const StoredFile* x, const StoredFile* y) { return x->ts > y->ts; });
        Reply r;
        r.cols = {"id", "name", "size", "uploader", "ts", "room"};
        for (size_t i = offset; i < v.size() && r.rows.size() < limit; ++i) {
            const StoredFile& f = *v[i];
            auto c = channels_.find(f.channelId);
            r.rows.push_back({std::to_string(f.id), clip(f.name, 80), std::to_string(f.size), f.uploader, std::to_string(f.ts),
                              c == channels_.end() ? std::string() : c->second.name});
        }
        r.msg = "Toplam: " + std::to_string(v.size()) + " · özel mesaj dosyaları (listelenmez): " + std::to_string(dmN) + " dosya, " +
                std::to_string(dmBytes) + " bayt";
        return r;
    }
    if (op == "file.delete" || op == "files.purge") {
        std::vector<uint64_t> victims;
        if (op == "file.delete") {
            const uint64_t id = argU64(a, "id", 0);
            auto it = files_.find(id);
            if (it == files_.end()) return Reply::fail("Dosya bulunamadı");
            if (!it->second.dmA.empty()) return Reply::fail("Özel mesaj dosyaları panelden yönetilemez");
            victims.push_back(id);
        } else {
            const uint64_t days = argU64(a, "days", 0, 3650);
            if (days < 1) return Reply::fail("En az 1 gün gerekli");
            if (!needConfirm()) return Reply::fail("Onay gerekli");
            const uint64_t cutoff = nowMs() - days * 86400000ull;
            for (const auto& [id, f] : files_)
                if (f.dmA.empty() && f.ts && f.ts < cutoff) victims.push_back(id);
        }
        uint64_t freed = 0;
        for (uint64_t id : victims) {
            auto it = files_.find(id);
            if (it == files_.end()) continue;
            std::error_code ec;
            fs::remove(storage_.filePath(id), ec);   // the path is built from the server's own id: an arbitrary path cannot be deleted
            filesTotal_ -= it->second.size;
            freed += it->second.size;
            files_.erase(it);
            proto::Writer w;
            w.u64(id);
            broadcast(proto::Msg::FileRemoved, w.buf);
        }
        if (!victims.empty() && !storage_.saveFiles(files_)) logLine("! could not write the file index (admin deletion)");
        return Reply::done(std::to_string(victims.size()) + " dosya silindi (" + std::to_string(freed) + " bayt)");
    }

    // ---- etkinlikler
    if (op == "act.list") {
        Reply r;
        // Installed package info comes only from real sources: activity.conf (SDK fields), the registry (files, size, content
        // digest) and the install record (.state/<id>.info, panel installs only). Unknown fields are empty.
        r.cols = {"id", "name", "version", "allowed", "active", "trusted", "data_bytes", "label", "author", "description", "api",
                  "files", "size", "origin", "installed_at", "installed_by", "participants"};
        for (const auto& [id, p] : activities_.packages(true)) {
            std::error_code ec;
            const auto sz = fs::exists(activityDataPath(id), ec) ? fs::file_size(activityDataPath(id), ec) : 0;
            uint64_t bytes = 0;
            for (const auto& f : p.files) bytes += f.size;
            const auto info = pluginInfo(id);
            const bool running = act_.active && act_.id == id;
            std::string origin = kTrustedActivities.count(id) ? "builtin" : info.count("origin") ? info.at("origin") : "folder";
            r.rows.push_back({id, p.name, p.version, activityAllowed(id) ? "1" : "0", running ? "1" : "0",
                              activityTrusted(id) ? "1" : "0", std::to_string(ec ? 0 : sz), p.versionLabel, p.author, p.description,
                              p.api ? std::to_string(p.api) : "", std::to_string(p.files.size()), std::to_string(bytes), origin,
                              info.count("at") ? info.at("at") : "", info.count("by") ? info.at("by") : "",
                              running ? std::to_string(act_.participants.size()) : "0"});
        }
        if (act_.active) r.msg = "Etkin oturum: " + act_.name + " (" + std::to_string(act_.participants.size()) + " katılımcı)";
        return r;
    }
    if (op == "act.stop") {
        if (!act_.active) return Reply::fail("Etkin etkinlik yok");
        endActivity("yönetici tarafından durduruldu");
        return Reply::done("Etkinlik durduruldu");
    }
    if (op == "act.cleardata") {
        const std::string id = argOf(a, "id");
        if (!ActivityRegistry::validId(id)) return Reply::fail("Geçersiz etkinlik kimliği");
        if (act_.active && act_.id == id) return Reply::fail("Etkinlik çalışıyor; önce durdurun");
        if (!needConfirm()) return Reply::fail("Onay gerekli");
        std::error_code ec;
        const bool had = fs::remove(activityDataPath(id), ec);
        return Reply::done(had ? "Etkinlik verisi silindi" : "Silinecek veri yok");
    }
    if (op == "act.allow") {
        admin::Args one{{"activities_allow", argOf(a, "list")}};
        return adminSettingsSet(s, one);
    }

    // ---- plugin package management (owner only — ownerOnly)
    if (op == "act.staged") {
        Reply r;
        r.cols = {"state", "error", "id", "name", "label", "author", "description", "api", "files", "size", "archive_bytes",
                  "archive_sha256", "version", "update", "old_version", "old_label", "running", "uploader", "file"};
        if (plugin_.state == 0) return r;
        const auto& m = plugin_.sum;
        const ActivityPackage* old = plugin_.state == 2 ? activities_.find(m.id) : nullptr;
        static const char* st[] = {"", "validating", "ready", "failed"};
        r.rows.push_back({st[plugin_.state], plugin_.error, m.id, m.name, m.versionLabel, m.author, m.description,
                          m.api ? std::to_string(m.api) : "", std::to_string(m.files), std::to_string(m.totalBytes),
                          std::to_string(m.archiveBytes), m.archiveSha256, m.version, old ? "1" : "0", old ? old->version : "",
                          old ? old->versionLabel : "", act_.active && act_.id == m.id ? "1" : "0", plugin_.uploader, plugin_.fileName});
        return r;
    }
    if (op == "act.discard") {
        if (plugin_.state == 1) return Reply::fail("Paket hâlâ doğrulanıyor");
        pluginDiscard();
        return Reply::done("Yüklenen paket atıldı");
    }
    if (op == "act.install") {
        if (plugin_.state != 2) return Reply::fail(plugin_.state == 1 ? "Paket hâlâ doğrulanıyor" : "Kurulacak doğrulanmış paket yok");
        if (!needConfirm()) return Reply::fail("Onay gerekli");
        const plugin::Summary m = plugin_.sum;
        // Safe update policy: the files of a running session are not changed
        if (act_.active && act_.id == m.id) return Reply::fail("Bu etkinliğin oturumu sürüyor; güncellemeden önce oturumu durdurun");
        const std::string A = activities_.dir(), dst = A + "/" + m.id, old = pluginStagingDir() + "/old-" + m.id;
        std::error_code ec;
        const bool existed = fs::exists(dst, ec);
        if (existed) {
            fs::remove_all(old, ec);
            ec.clear();
            fs::rename(dst, old, ec);
            if (ec) return Reply::fail("Eski paket kenara alınamadı: " + ec.message());
        }
        ec.clear();
        fs::rename(plugin_.dir, dst, ec);
        if (ec) {
            std::error_code e2;
            if (existed) fs::rename(old, dst, e2);   // no half install: put the old package back
            return Reply::fail("Kurulum başarısız, eski paket korundu: " + ec.message());
        }
        fs::remove_all(old, ec);
        // Install record (display + trust origin only) and removal from the tombstone list
        fs::create_directories(A + "/.state", ec);
        std::string info = "origin=uploaded\nby=" + admin::AuditLog::clean(s.adminName, 32) + "\nat=" + std::to_string(nowMs()) +
                           "\narchive_sha256=" + m.archiveSha256 + "\nversion=" + m.version + "\n";
        Storage::atomicWrite(pluginInfoPath(m.id), info);
        {
            std::set<std::string> rm = activities_.removedIds();
            if (rm.erase(m.id)) {
                std::string body;
                for (const auto& x : rm) body += x + "\n";
                Storage::atomicWrite(A + "/.removed", body);
            }
        }
        std::error_code e3;
        fs::remove(plugin_.archive, e3);
        plugin_ = PluginStage{};
        activities_.invalidate();
        logLine("  plugin installed: %s (%s, digest %s) - %s", m.id.c_str(), m.versionLabel.c_str(), m.version.c_str(), s.adminName.c_str());
        // A new or updated package starts OFF: "Enable for users" is needed explicitly
        const bool wasOn = activityAllowed(m.id);
        if (wasOn) {
            const Reply off = pluginSetAllowed(s, m.id, false);
            if (!off.ok) return Reply::fail("Kuruldu ancak kapatılamadı: " + off.msg);
        }
        return Reply::done(std::string(existed ? "Güncellendi" : "Kuruldu") +
                           " (kullanıcılara kapalı). Açmak için 'Kullanıcılara aç'. İstemciler yeni içerik özeti için yeniden güven onayı ister.");
    }
    if (op == "act.enable" || op == "act.disable") {
        const std::string id = argOf(a, "id");
        if (!ActivityRegistry::validId(id) || !activities_.find(id)) return Reply::fail("Etkinlik bulunamadı");
        const bool on = op == "act.enable";
        if (on && !activityTrusted(id)) return Reply::fail("Bu paket panelden açılamaz (sunucu klasöründen gelen, güvenilmeyen paket)");
        Reply r = pluginSetAllowed(s, id, on);
        if (r.ok && !on && act_.active && act_.id == id)
            r.msg = "Kapatıldı; yeni oturum açılamaz. Süren oturum (" + std::to_string(act_.participants.size()) +
                    " katılımcı) devam ediyor — durdurmak için 'Etkin oturumu durdur'.";
        return r;
    }
    if (op == "act.remove") {
        const std::string id = argOf(a, "id");
        if (!ActivityRegistry::validId(id) || !activities_.find(id)) return Reply::fail("Etkinlik bulunamadı");
        if (kTrustedActivities.count(id)) return Reply::fail("Varsayılan etkinlik kaldırılamaz; kullanıcılara kapatabilirsiniz");
        if (act_.active && act_.id == id) return Reply::fail("Etkinlik çalışıyor; önce oturumu durdurun");
        if (!needConfirm()) return Reply::fail("Onay gerekli");
        if (activityAllowed(id)) {
            const Reply off = pluginSetAllowed(s, id, false);
            if (!off.ok) return Reply::fail("Kapatılamadı: " + off.msg);
        }
        // Tombstone first (must not come back after a restart/install.sh), then the package folder
        std::set<std::string> rm = activities_.removedIds();
        rm.insert(id);
        std::string body;
        for (const auto& x : rm) body += x + "\n";
        if (!Storage::atomicWrite(activities_.dir() + "/.removed", body)) return Reply::fail("Kaldırma kaydı yazılamadı");
        std::error_code ec;
        const std::string trash = pluginStagingDir() + "/trash-" + id + "-" + std::to_string(++pluginToken_);
        fs::create_directories(pluginStagingDir(), ec);
        fs::rename(activities_.dir() + "/" + id, trash, ec);
        if (!ec) fs::remove_all(trash, ec);
        fs::remove(pluginInfoPath(id), ec);
        activities_.invalidate();
        bool dataGone = false;
        if (argOf(a, "data") == "1") dataGone = fs::remove(activityDataPath(id), ec);
        logLine("  plugin removed: %s%s - %s", id.c_str(), dataGone ? " (data deleted)" : "", s.adminName.c_str());
        return Reply::done(dataGone ? "Paket ve kayıtlı verisi kaldırıldı" : "Paket kaldırıldı (kayıtlı verisi korundu)");
    }

    // ---- settings / administrators / audit
    if (op == "settings.get") return adminSettingsGet();
    if (op == "settings.set") return adminSettingsSet(s, a);
    if (op == "audit.list") {
        Reply r;
        r.cols = {"ts", "admin", "ip", "op", "target", "result", "note"};
        r.rows = audit_.recent(size_t(argU64(a, "limit", 100, 300)));
        return r;
    }
    if (op == "admins.list") {
        adminStore_.refresh();
        Reply r;
        r.cols = {"name", "role", "disabled", "created", "changed", "online"};
        for (const auto& [k, acc] : adminStore_.all()) {
            bool on = false;
            for (const auto& x : sessions_) on |= !x->adminName.empty() && admin::lower(x->adminName) == k;
            r.rows.push_back({acc.name, acc.role, acc.disabled ? "1" : "0", std::to_string(acc.createdMs), std::to_string(acc.changedMs), on ? "1" : "0"});
        }
        r.msg = "Hesap oluşturma ve parola değiştirme yalnız terminalden: sona-server --admin-add / --admin-passwd";
        return r;
    }
    if (op == "admin.setrole" || op == "admin.disable") {
        const std::string nm = argOf(a, "name");
        if (admin::lower(nm) == admin::lower(s.adminName)) return Reply::fail("Kendi yönetici hesabın üzerinde işlem yapılamaz");
        const std::string err = op == "admin.setrole" ? adminStore_.setFlags(nm, "role", argOf(a, "role"))
                                                       : adminStore_.setFlags(nm, "disabled", argOf(a, "on") == "1" ? "1" : "0");
        if (!err.empty()) return Reply::fail(err);
        adminSweepAt_ = {};
        adminSweep(Clock::now());   // affected open sessions are revoked at once
        return Reply::done("Güncellendi; hedef yöneticinin açık oturumu geçersizleşti");
    }
    return Reply::fail("Bilinmeyen işlem");
}

// ----------------------------------------------------------------------------- eklenti paketleri (15.2.2 F)
std::map<std::string, std::string> Server::pluginInfo(const std::string& id) const {
    std::map<std::string, std::string> m;
    std::ifstream in(pluginInfoPath(id));
    for (std::string line; std::getline(in, line);)
        if (const auto eq = line.find('='); eq != std::string::npos) m[line.substr(0, eq)] = line.substr(eq + 1);
    return m;
}

// Trusted = the defaults shipped with the release or a package the owner verified and installed from the panel. Old or
// unknown packages dropped into the server folder by hand cannot be enabled from the panel (server.conf only).
bool Server::activityTrusted(const std::string& id) const {
    if (kTrustedActivities.count(id)) return true;
    const auto m = pluginInfo(id);
    auto it = m.find("origin");
    return it != m.end() && it->second == "uploaded";
}

admin::Reply Server::pluginSetAllowed(Session& s, const std::string& id, bool on) {
    std::vector<std::string> cur;
    bool star = false;
    for (const auto& x : cfg_.activitiesAllow) star = star || x == "*";
    if (star) {   // "*" (all) is turned into an explicit list: trusted ones only (setting validation already requires it)
        for (const auto& [pid, p] : activities_.packages(true))
            if (activityTrusted(pid)) cur.push_back(pid);
    } else {
        for (const auto& x : cfg_.activitiesAllow)
            if (activityTrusted(x)) cur.push_back(x);
    }
    cur.erase(std::remove(cur.begin(), cur.end(), id), cur.end());
    if (on) cur.push_back(id);
    std::string list;
    for (const auto& x : cur) list += (list.empty() ? "" : ",") + x;
    if (list.empty()) list = ",";   // empty list = none (the settings writer must not take an empty value as "no change")
    admin::Args one{{"activities_allow", list}};
    admin::Reply r = adminSettingsSet(s, one);
    if (r.ok) r.msg = on ? "Kullanıcılara açıldı" : "Kullanıcılara kapatıldı";
    return r;
}

void Server::pluginDiscard() {
    std::error_code ec;
    if (!plugin_.archive.empty()) fs::remove(plugin_.archive, ec);
    if (!plugin_.dir.empty()) fs::remove_all(plugin_.dir, ec);
    plugin_ = PluginStage{};
}

uint64_t Server::finalizePluginUpload(Upload& up) {
    std::error_code ec;
    auto discard = [&] {
        std::error_code rm;
        fs::remove(up.path, rm);
        fs::remove(up.path + ".meta", rm);
    };
    Session* own = findUserByName(up.ownerL);
    if (!own || !adminStillValid(*own) || own->adminRole != "owner" || plugin_.state == 1 || stopping_) { discard(); return 0; }
    pluginDiscard();   // the previous (ready or failed) stage is dropped: one slot
    fs::create_directories(pluginStagingDir(), ec);
    const uint64_t token = ++pluginToken_;
    const std::string archive = pluginStagingDir() + "/upload-" + std::to_string(token) + ".zip";
    const std::string dir = pluginStagingDir() + "/pkg-" + std::to_string(token);
    ec.clear();
    fs::rename(up.path, archive, ec);
    if (ec) {
        ec.clear();
        fs::copy_file(up.path, archive, fs::copy_options::overwrite_existing, ec);
        std::error_code e2;
        fs::remove(up.path, e2);
        if (ec) { discard(); return 0; }
    }
    fs::remove(up.path + ".meta", ec);
    // Id hint when the archive has no root folder: stem of the file name ([a-z0-9-_] only; the validator checks again)
    std::string hint;
    {
        std::string base = up.fileName;
        if (const auto dot = base.rfind('.'); dot != std::string::npos) base = base.substr(0, dot);
        for (char c : base) {
            const char l = char(std::tolower(static_cast<unsigned char>(c)));
            if ((l >= 'a' && l <= 'z') || (l >= '0' && l <= '9') || l == '-' || l == '_') hint += l;
        }
    }
    plugin_.state = 1;
    plugin_.token = token;
    plugin_.archive = archive;
    plugin_.dir = dir;
    plugin_.uploader = own->adminName;
    plugin_.fileName = up.fileName;
    logLine("  plugin package uploaded, verifying: %s (%.1f MB) - %s", up.fileName.c_str(), double(up.size) / 1048576.0,
            own->adminName.c_str());
    if (pluginThread_.joinable()) pluginThread_.join();   // the previous verification finished (state was not 1)
    pluginThread_ = std::thread([this, token, archive, dir, hint] {
        plugin::Result res = plugin::validateAndExtract(archive, dir, hint);
        if (stopping_) return;
        asio::post(io_, [this, token, res = std::move(res)]() mutable { pluginValidated(token, std::move(res)); });
    });
    return token;
}

void Server::pluginValidated(uint64_t token, plugin::Result res) {
    std::error_code ec;
    if (token != plugin_.token || plugin_.state != 1) {   // dropped meanwhile
        if (res.ok) fs::remove_all(pluginStagingDir() + "/pkg-" + std::to_string(token), ec);
        return;
    }
    if (res.ok) {
        plugin_.state = 2;
        plugin_.sum = std::move(res.sum);
        logLine("  plugin package verified: %s %s (%zu files, digest %s)", plugin_.sum.id.c_str(), plugin_.sum.versionLabel.c_str(),
                plugin_.sum.files, plugin_.sum.version.c_str());
    } else {
        plugin_.state = 3;
        plugin_.error = res.error;
        fs::remove(plugin_.archive, ec);
        fs::remove_all(plugin_.dir, ec);
        logLine("  plugin package rejected: %s", res.error.c_str());
    }
}
