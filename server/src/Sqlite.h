#pragma once
// =============================================================================
//  Small RAII wrappers over the SQLite C API (NO ORM/framework).
//  A connection belongs to one thread (SQLITE_OPEN_NOMUTEX): not shared.
//  All external input is bound with bind_*; SQL text is constant strings only.
// =============================================================================
#include <cstdint>
#include <string>

#include "sqlite3.h"

namespace sq {

class Db {
public:
    Db() = default;
    Db(const Db&) = delete;
    Db& operator=(const Db&) = delete;
    ~Db() { close(); }

    bool open(const std::string& path, std::string& err, int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE) {
        const int rc = sqlite3_open_v2(path.c_str(), &db_, flags | SQLITE_OPEN_NOMUTEX, nullptr);
        if (rc != SQLITE_OK) {
            err = std::string("cannot open sqlite: ") + (db_ ? sqlite3_errmsg(db_) : sqlite3_errstr(rc));
            close();
            return false;
        }
        return true;
    }
    // Returns false if closing fails (an open statement is left): tests treat it as an error.
    bool close() {
        if (!db_) return true;
        const int rc = sqlite3_close(db_);
        if (rc == SQLITE_OK) db_ = nullptr;
        return rc == SQLITE_OK;
    }
    sqlite3* get() const { return db_; }
    explicit operator bool() const { return db_ != nullptr; }
    std::string error() const { return db_ ? sqlite3_errmsg(db_) : "not connected"; }
    int errcode() const { return db_ ? sqlite3_extended_errcode(db_) : SQLITE_MISUSE; }

    // Constant SQL without parameters (schema, pragma). NOT to be called with external input.
    bool exec(const char* sql) { return sqlite3_exec(db_, sql, nullptr, nullptr, nullptr) == SQLITE_OK; }

private:
    sqlite3* db_ = nullptr;
};

class Stmt {
public:
    Stmt() = default;
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;
    ~Stmt() { sqlite3_finalize(st_); }

    bool prepare(Db& db, const char* sql) {
        sqlite3_finalize(st_);
        st_ = nullptr;
        return sqlite3_prepare_v3(db.get(), sql, -1, SQLITE_PREPARE_PERSISTENT, &st_, nullptr) == SQLITE_OK;
    }
    // Called before every use: previous bindings and row position are cleared.
    void reset() { sqlite3_reset(st_); sqlite3_clear_bindings(st_); }

    Stmt& i64(int idx, int64_t v) { sqlite3_bind_int64(st_, idx, v); return *this; }
    Stmt& u64(int idx, uint64_t v) { sqlite3_bind_int64(st_, idx, int64_t(v)); return *this; }
    // SQLITE_TRANSIENT: SQLite makes its own copy. With SQLITE_STATIC, binding temporaries (such as clean(x)) would
    // read freed memory before step() (ASan: stack-use-after-scope); the copy cost is negligible on the measured write path.
    Stmt& text(int idx, const std::string& v) {
        sqlite3_bind_text(st_, idx, v.data(), int(v.size()), SQLITE_TRANSIENT);
        return *this;
    }

    int step() { return sqlite3_step(st_); }                    // SQLITE_ROW / SQLITE_DONE / hata
    bool done() { return step() == SQLITE_DONE; }              // write statements: success = DONE

    int64_t colI64(int c) const { return sqlite3_column_int64(st_, c); }
    uint64_t colU64(int c) const { return uint64_t(sqlite3_column_int64(st_, c)); }
    std::string colText(int c) const {
        const auto* p = reinterpret_cast<const char*>(sqlite3_column_text(st_, c));
        return p ? std::string(p, size_t(sqlite3_column_bytes(st_, c))) : std::string();
    }
    sqlite3_stmt* get() const { return st_; }

private:
    sqlite3_stmt* st_ = nullptr;
};

// BEGIN IMMEDIATE ... COMMIT; ROLLBACK if left without commit().
class Tx {
public:
    explicit Tx(Db& db) : db_(db) { open_ = db_.exec("BEGIN IMMEDIATE"); }
    Tx(const Tx&) = delete;
    Tx& operator=(const Tx&) = delete;
    ~Tx() { if (open_) db_.exec("ROLLBACK"); }
    bool ok() const { return open_; }
    bool commit() {
        if (!open_) return false;
        open_ = false;
        if (db_.exec("COMMIT")) return true;
        err_ = db_.errcode();   // ROLLBACK resets the error state: save it first
        db_.exec("ROLLBACK");   // COMMIT failed: roll back if the transaction is still open (SQLITE_BUSY etc.)
        return false;
    }
    int err() const { return err_; }   // extended error code of COMMIT if commit() failed

private:
    Db& db_;
    bool open_ = false;
    int err_ = 0;
};

}  // namespace sq
