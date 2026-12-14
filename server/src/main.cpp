// Sona Server entry point
//   telsiz-server [-c /etc/telsiz/server.conf] [--port N]
//   Administration (with the server STOPPED; the telsiz-admin script does that itself):
//     --reset [--yes]          delete all data (messages, users, files, rooms), back to a fresh install
//     --release-user <name>    drop the device binding of a name (the user can sign in from a new computer)
//     --delete-user <name>     delete the account (the name becomes free; old messages show as "unknown")
//     --list-users             list registered accounts
//   Administrator accounts (the password is read from the terminal or from stdin, never from argv):
//     --admin-add <name> [--role owner|moderator] | --admin-passwd <name> | --admin-list |
//     --admin-disable <name> | --admin-enable <name> | --admin-remove <name>
//     --admin-has-owner        exit 0 if an enabled owner exists, 3 if not
//   TLS identity:
//     --gen-cert [--san <ip|name>]...    create key and certificate (never overwrites), print the fingerprint
//     --renew-cert [--san <ip|name>]...  renew the certificate with the same key (fingerprint unchanged)
//     --fingerprint                      print the certificate fingerprint
//   Connection file:
//     --export-connection <file|-> --address <host or IP>
//   SQLite backend (EXPERIMENTAL; docs/SQLITE_STORAGE_PLAN.md), with the server STOPPED:
//     --migrate-sqlite [--dry-run] [--allow-malformed]   move the flat-file data into sona.db (source untouched)
//     --verify-db              integrity check of sona.db
//     --backup <file>          online backup (safe while the server runs; refuses an existing target)
//     --restore <file>         restore a backup (server stopped; the current sona.db is moved aside, not deleted)
//     --export-files <dir>     write the SQLite data back to the flat-file layout (into a new, empty directory)
//   Diagnostics (safe while the server runs; does not write to the data directory):
//     --convert-test <file> [--work <dir>] [--vm-mb N] [--mem-mb N]   only with SONA_ENABLE_PRESENTATION=ON
#include "Server.h"
#include "ConnectionExport.h"
#ifdef SONA_WITH_SQLITE
#include "Migrate.h"
#endif

#include <algorithm>
#include <csignal>
#include <termios.h>
#include <unistd.h>
#include <functional>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <iostream>
#include <string>

namespace {
std::string lowerAsciiStr(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}
std::string fmtTime(uint64_t ms) {
    if (!ms) return "-";
    const std::time_t t = std::time_t(ms / 1000);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", std::localtime(&t));
    return buf;
}
} // namespace

int main(int argc, char** argv) {
    std::string configPath = "/etc/telsiz/server.conf";
    int portOverride = 0;
    std::string adminCmd, adminArg, adminRole = "owner";
    std::string convertFile, workDir = "/tmp", address;
    int testVmMb = 0, testMemMb = 0;
    bool yes = false, dryRun = false, allowMalformed = false;
    std::vector<std::string> san;
    (void)dryRun; (void)allowMalformed;   // used only in SQLite builds
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if ((a == "-c" || a == "--config") && i + 1 < argc) configPath = argv[++i];
        else if (a == "--reset") adminCmd = "reset";
        else if (a == "--yes" || a == "-y") yes = true;
        else if (a == "--list-users") adminCmd = "list";
        else if (a == "--gen-cert" || a == "--renew-cert" || a == "--fingerprint") adminCmd = a.substr(2);
        else if (a == "--san" && i + 1 < argc) san.emplace_back(argv[++i]);
        else if (a == "--migrate-sqlite") adminCmd = "migrate";
        else if (a == "--verify-db") adminCmd = "verify";
        else if ((a == "--backup" || a == "--restore" || a == "--export-files") && i + 1 < argc) {
            adminCmd = a == "--backup" ? "backup" : a == "--restore" ? "restore" : "export";
            adminArg = argv[++i];
        }
        else if (a == "--convert-test" && i + 1 < argc) { adminCmd = "convert-test"; convertFile = argv[++i]; }
        else if (a == "--work" && i + 1 < argc) workDir = argv[++i];
        else if (a == "--vm-mb" && i + 1 < argc) testVmMb = std::atoi(argv[++i]);     // --convert-test only
        else if (a == "--mem-mb" && i + 1 < argc) testMemMb = std::atoi(argv[++i]);   // --convert-test only
        else if (a == "--dry-run") dryRun = true;
        else if (a == "--allow-malformed") allowMalformed = true;
        else if ((a == "--release-user" || a == "--delete-user") && i + 1 < argc) {
            adminCmd = a == "--release-user" ? "release" : "delete";
            adminArg = argv[++i];
        }
        else if (a == "--admin-list") adminCmd = "admin-list";
        else if (a == "--admin-has-owner") adminCmd = "admin-has-owner";
        else if (a == "--export-connection" && i + 1 < argc) { adminCmd = "export-connection"; adminArg = argv[++i]; }
        else if (a == "--address" && i + 1 < argc) address = argv[++i];
        else if ((a == "--admin-add" || a == "--admin-passwd" || a == "--admin-remove" || a == "--admin-disable" || a == "--admin-enable") && i + 1 < argc) {
            adminCmd = a.substr(2);
            adminArg = argv[++i];
        }
        else if (a == "--role" && i + 1 < argc) adminRole = argv[++i];
        else if (a == "--port" && i + 1 < argc) portOverride = std::atoi(argv[++i]);
        else if (a == "-v" || a == "--version") {
            std::printf("Sona Server 2.12.0 (protocol v%u)\n", proto::kProtocolVersion);
#ifdef SONA_WITH_SQLITE
            std::printf("sqlite %s\n", SqliteStore::versionString().c_str());
#else
            std::printf("sqlite: not built (SONA_SQLITE=OFF)\n");
#endif
            return 0;
        }
        else if (a == "-h" || a == "--help") {
            std::printf("Sona Server - usage: sona-server [-c config] [--port N]\n"
                        "Data:    --reset [--yes] | --release-user <name> | --delete-user <name> | --list-users\n"
                        "Admins:  --admin-add <name> [--role owner|moderator] | --admin-passwd <name> | --admin-list |\n"
                        "         --admin-disable <name> | --admin-enable <name> | --admin-remove <name> | --admin-has-owner\n"
                        "         (passwords are read from the terminal or stdin)\n"
                        "TLS:     --gen-cert [--san <ip|name>] | --renew-cert [--san <ip|name>] | --fingerprint\n"
                        "Connect: --export-connection <file|-> --address <host or IP>\n"
                        "SQLite (experimental): --migrate-sqlite [--dry-run] [--allow-malformed] | --verify-db\n"
                        "                       --backup <file> | --restore <file> | --export-files <dir>\n"
                        "Diagnostics: --convert-test <presentation> [--work <dir>] [--vm-mb N] [--mem-mb N]\n");
            return 0;
        } else {
            std::fprintf(stderr, "Unknown argument: %s\n", a.c_str());
            return 2;
        }
    }

    Config cfg;
    std::string err;
    if (!cfg.load(configPath, err)) {
        // No file: run with defaults. Syntax error: stop.
        FILE* f = std::fopen(configPath.c_str(), "r");
        if (f) {
            std::fclose(f);
            logLine("ERROR: %s", err.c_str());
            return 1;
        }
        logLine("warning: %s - using default settings", err.c_str());
        if (cfg.dataDir == "/var/lib/telsiz") cfg.dataDir = "./telsiz-data";
    }
    cfg.sourcePath = configPath;
    cfg.overlayPath = cfg.dataDir + "/panel.conf";
    if (::access(cfg.overlayPath.c_str(), F_OK) == 0) {   // admin panel settings (override server.conf)
        std::string oerr;
        if (!cfg.load(cfg.overlayPath, oerr)) { logLine("ERROR: %s", oerr.c_str()); return 1; }
    }
    if (portOverride > 0) cfg.port = uint16_t(portOverride);
    {
        const auto slash = configPath.find_last_of('/');
        const std::string dir = slash == std::string::npos ? "." : configPath.substr(0, slash);
        if (cfg.tlsCert.empty()) cfg.tlsCert = dir + "/tls.crt";
        if (cfg.tlsKey.empty()) cfg.tlsKey = dir + "/tls.key";
    }

    // ------------------------------------------------------------ presentation conversion diagnostics
    if (adminCmd == "convert-test") {
        // The data directory is redirected to a temporary one: storage, accounts and files are not opened.
        cfg.convertLockPath = cfg.dataDir + "/convert.lock";   // same lock as the service (one soffice process tree at a time)
        std::string tpl = workDir + "/sona-tani-XXXXXX";
        if (!::mkdtemp(tpl.data())) { logLine("ERROR: cannot create temporary directory: %s", workDir.c_str()); return 1; }
        cfg.dataDir = tpl;
        cfg.storageBackend = "file";
        // limits for this diagnostic run only (the running service is not affected)
        if (testVmMb > 0) cfg.convertVmMb = std::clamp(testVmMb, 512, 262144);
        if (testMemMb > 0) cfg.convertMemMb = std::clamp(testMemMb, 256, 65536);
        int rc = 1;
        {
            asio::io_context io;
            Server srv(io, cfg);
            rc = srv.convertSelfTest(convertFile);
        }
        std::error_code ec;
        std::filesystem::remove_all(tpl, ec);
        return rc;
    }

    // ------------------------------------------------------------ administrator accounts (the password never appears in argv)
    if (adminCmd.rfind("admin-", 0) == 0) {
        admin::AdminStore store(cfg.dataDir);
        store.refresh();
        auto readPw = [](const char* prompt) {
            std::string pw;
            const bool tty = ::isatty(0);
            termios old{};
            if (tty) {
                std::fprintf(stderr, "%s", prompt);
                tcgetattr(0, &old);
                termios t = old;
                t.c_lflag &= ~tcflag_t(ECHO);
                tcsetattr(0, TCSANOW, &t);
            }
            std::getline(std::cin, pw);
            if (tty) { tcsetattr(0, TCSANOW, &old); std::fprintf(stderr, "\n"); }
            return pw;
        };
        std::string e;
        if (adminCmd == "admin-has-owner") {
            for (const auto& [k, a] : store.all())
                if (a.role == "owner" && !a.disabled) return 0;
            return 3;
        }
        if (adminCmd == "admin-list") {
            std::printf("%-24s %-10s %-8s\n", "NAME", "ROLE", "STATE");
            for (const auto& [k, a] : store.all()) std::printf("%-24s %-10s %-8s\n", a.name.c_str(), a.role.c_str(), a.disabled ? "disabled" : "enabled");
            return 0;
        }
        if (adminCmd == "admin-add" || adminCmd == "admin-passwd") {
            std::string pw = readPw("Administrator password (at least 10 characters): ");
            if (::isatty(0)) {
                const std::string again = readPw("Repeat the password: ");
                if (again != pw) { std::fprintf(stderr, "ERROR: passwords do not match\n"); return 1; }
            }
            e = store.set(adminArg, pw, adminRole, adminCmd == "admin-add");
            OPENSSL_cleanse(pw.data(), pw.size());
        } else if (adminCmd == "admin-remove") e = store.setFlags(adminArg, "remove", "");
        else if (adminCmd == "admin-disable") e = store.setFlags(adminArg, "disabled", "1");
        else if (adminCmd == "admin-enable") e = store.setFlags(adminArg, "disabled", "0");
        if (!e.empty()) { std::fprintf(stderr, "ERROR: %s\n", e.c_str()); return 1; }
        std::printf("Done. Open administrator sessions are invalidated immediately when permissions change.\n");
        return 0;
    }

    // ------------------------------------------------------------ connection file (reads config and certificate only)
    if (adminCmd == "export-connection") {
        std::string json;
        if (!connfile::build(cfg.serverName, address, cfg.port, cfg.tlsCert, json, err)) {
            std::fprintf(stderr, "ERROR: %s\n", err.c_str());
            return 1;
        }
        if (adminArg == "-") { std::fputs(json.c_str(), stdout); return 0; }
        std::ofstream out(adminArg, std::ios::trunc | std::ios::binary);
        out << json;
        out.close();
        if (!out) { std::fprintf(stderr, "ERROR: cannot write %s\n", adminArg.c_str()); return 1; }
        std::printf("Connection file: %s\n", adminArg.c_str());
        return 0;
    }

    // ------------------------------------------------------------ TLS identity (does not touch the data directory)
    if (adminCmd == "gen-cert" || adminCmd == "renew-cert" || adminCmd == "fingerprint") {
        if (adminCmd == "gen-cert" && !tls::generate(cfg.tlsCert, cfg.tlsKey, san, err)) {
            std::fprintf(stderr, "ERROR: %s\n", err.c_str());
            return 1;
        }
        if (adminCmd == "renew-cert" && !tls::renew(cfg.tlsCert, cfg.tlsKey, san, err)) {
            std::fprintf(stderr, "ERROR: %s\n", err.c_str());
            return 1;
        }
        std::string fp, notAfter;
        bool expired = false;
        if (!tls::fingerprint(cfg.tlsCert, fp, notAfter, expired, err)) {
            std::fprintf(stderr, "ERROR: %s\n", err.c_str());
            return 1;
        }
        std::printf("certificate: %s\nkey:         %s\nexpires:     %s%s\nfingerprint (SPKI SHA-256): %s\n", cfg.tlsCert.c_str(),
                    cfg.tlsKey.c_str(), notAfter.c_str(), expired ? "  (EXPIRED)" : "", fp.c_str());
        return 0;
    }

    // ------------------------------------------------------------ SQLite migration and verification
    if (adminCmd == "migrate" || adminCmd == "verify" || adminCmd == "backup" || adminCmd == "restore" || adminCmd == "export") {
#ifndef SONA_WITH_SQLITE
        std::fprintf(stderr, "ERROR: this binary was built without SQLite (SONA_SQLITE=OFF)\n");
        return 1;
#else
        if (adminCmd == "backup") {   // no lock: a backup can be taken while the server runs
            std::string msg;
            int64_t bytes = 0;
            const bool ok = migrate::backup(cfg.dataDir, adminArg, msg, bytes);
            if (ok) std::printf("Backup written: %s (%lld bytes, integrity_check ok)\n"
                                "WARNING: this is a backup of sona.db ONLY (messages, DMs, accounts, profile records, read marks, room and file INDEX).\n"
                                "  Shared file contents (files/), profile images (profiles/), uploads (uploads/) and activity data\n"
                                "  (activity-data/) are NOT included; for a full backup stop the server and copy the data directory too.\n",
                                adminArg.c_str(), (long long)bytes);
            else std::fprintf(stderr, "ERROR: %s\n", msg.c_str());
            return ok ? 0 : 1;
        }
        if (adminCmd == "restore" || adminCmd == "export") {
            Storage st(cfg.dataDir, false);
            if (!st.lockOnly(err)) { std::fprintf(stderr, "ERROR: %s\n", err.c_str()); return 1; }
            bool ok;
            if (adminCmd == "restore") {
                ok = migrate::restore(cfg.dataDir, adminArg, err);
                if (ok) std::printf("Restored. The previous sona.db (if any) was kept as sona.db.onceki-*. Check with --verify-db.\n");
            } else {
                uint64_t n = 0;
                ok = migrate::exportFiles(cfg.dataDir, adminArg, err, n);
                if (ok) std::printf("Exported: %s (%llu messages). For an older binary remove the 'storage' line and point data_dir here.\n",
                                    adminArg.c_str(), (unsigned long long)n);
            }
            if (!ok) std::fprintf(stderr, "ERROR: %s\n", err.c_str());
            return ok ? 0 : 1;
        }
        if (adminCmd == "verify") {
            Storage st(cfg.dataDir, true);
            if (!st.init(err)) { std::fprintf(stderr, "ERROR: %s\n", err.c_str()); return 1; }
            std::string rep;
            const bool ok = st.sql()->integrityOk(rep);
            std::printf("integrity_check + foreign_key_check: %s\n", ok ? "ok" : rep.c_str());
            {   // file index (db) against blobs (files/<id>.bin): informational, does not change the exit code
                const auto idx = st.sql()->loadFiles();
                uint64_t noBlob = 0, orphanBlob = 0;
                std::error_code fec;
                for (const auto& [id, f] : idx) if (!fs::exists(st.filePath(id), fec)) ++noBlob;
                for (const auto& ent : fs::directory_iterator(cfg.dataDir + "/files", fec)) {
                    if (ent.path().extension() != ".bin") continue;
                    try { if (!idx.count(std::stoull(ent.path().stem().string()))) ++orphanBlob; } catch (...) { ++orphanBlob; }
                }
                std::printf("file index: %zu records; missing content (files/<id>.bin): %llu; content without an index record: %llu\n",
                            idx.size(), (unsigned long long)noBlob, (unsigned long long)orphanBlob);
            }
            st.close();
            return ok ? 0 : 1;
        }
        Storage st(cfg.dataDir, false);   // takes the directory lock (refused while the server runs); never writes to the source
        if (!st.init(err)) { std::fprintf(stderr, "ERROR: %s\n", err.c_str()); return 1; }
        migrate::Report R;
        const bool ok = migrate::run(cfg.dataDir, dryRun, allowMalformed, R, err);
        R.reportPath = cfg.dataDir + "/migration-report-" + migrate::stamp() + (dryRun ? "-dryrun" : "") + ".json";
        { std::ofstream rf(R.reportPath, std::ios::trunc); rf << migrate::toJson(R); }
        std::printf("%s: %s (report: %s)\n", dryRun ? "DRY RUN" : "MIGRATION", ok ? "SUCCESS" : "FAILED", R.reportPath.c_str());
        std::printf("  messages %llu, broken source records %llu, file rows with missing content %llu, orphan delete records %llu, verification %s, activated: %s\n",
                    (unsigned long long)R.src["messages"].n, (unsigned long long)R.malformedCount, (unsigned long long)R.missingContent,
                    (unsigned long long)R.orphanTombstones, R.verified ? "passed" : "failed", R.activated ? "yes" : "no");
        if (!ok) std::fprintf(stderr, "ERROR: %s\n", err.c_str());
        else if (!dryRun) std::printf("Source files were NOT changed. Start the server with 'storage = sqlite'; use --export-files to go back.\n");
        return ok ? 0 : 1;
#endif
    }

    // ------------------------------------------------------------ data administration
    if (!adminCmd.empty()) {
        Storage st(cfg.dataDir, cfg.storageBackend == "sqlite");
        if (!st.init(err)) { std::fprintf(stderr, "ERROR: %s\n", err.c_str()); return 1; }
        if (adminCmd == "reset") {
            if (!yes) {
                std::printf("WARNING: ALL data in %s will be deleted (messages, direct messages, files, users,\n"
                            "profiles, rooms). Configuration and password are kept. Type RESET to confirm: ", cfg.dataDir.c_str());
                std::fflush(stdout);
                std::string answer;
                std::getline(std::cin, answer);
                if (answer != "RESET" && answer != "SIFIRLA") { std::printf("Cancelled.\n"); return 1; }
            }
            if (!st.wipeAll(err)) { std::fprintf(stderr, "ERROR: %s\n", err.c_str()); return 1; }
            std::printf("Server data was reset: %s\n", cfg.dataDir.c_str());
            return 0;
        }
        struct CloseOnExit { Storage& s; ~CloseOnExit() { s.close(); } } closeOnExit{st};   // sqlite: clean close
        auto accs = st.loadAccounts();
        if (adminCmd == "list") {
            std::printf("%-6s %-24s %-8s %-17s %s\n", "ID", "NAME", "DEVICE", "LAST SEEN", "CREATED");
            for (const auto& [l, a] : accs)
                std::printf("%-6u %-24s %-8s %-17s %s\n", a.id, a.name.c_str(), a.deviceHash.empty() ? "free" : "bound",
                            fmtTime(a.lastSeenMs).c_str(), fmtTime(a.createdMs).c_str());
            std::printf("%zu accounts\n", accs.size());
            return 0;
        }
        const std::string l = lowerAsciiStr(adminArg);
        auto it = accs.find(l);
        if (it == accs.end()) { std::fprintf(stderr, "No account named '%s'\n", adminArg.c_str()); return 1; }
        if (adminCmd == "release") {
            it->second.deviceHash.clear();
            st.saveAccounts(accs);
            std::printf("Device binding of '%s' removed: the next computer that connects takes the name.\n", it->second.name.c_str());
        } else {
            accs.erase(it);
            st.saveAccounts(accs);
            std::printf("Account '%s' deleted.\n", adminArg.c_str());
        }
        return 0;
    }

    std::signal(SIGPIPE, SIG_IGN);
    asio::io_context io(1);
    Server server(io, cfg);
    if (!server.start(err)) {
        logLine("ERROR: %s", err.c_str());
        return 1;
    }

    asio::signal_set signals(io, SIGINT, SIGTERM);
    signals.async_wait([&](const asio::error_code&, int sig) {
        logLine("signal %d received, shutting down", sig);
        io.stop();
    });

    // SIGHUP: reload the TLS certificate (certbot deploy hook; open connections stay up)
    asio::signal_set reload(io, SIGHUP);
    std::function<void()> armReload = [&] {
        reload.async_wait([&](const asio::error_code& ec, int) {
            if (ec) return;
            server.reloadTlsFromSignal();
            armReload();
        });
    };
    armReload();

    io.run();
    server.flush();
    logLine("server stopped");
    return 0;
}
