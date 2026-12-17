//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileSqlite.h
//
//  Small RAII helpers for the profile SQLite stores: a prepared statement and an atomic
//  transaction guard so exec/prepare/bind/finalize boilerplate lives in one place.
//

#ifndef ES_APP_PROFILES_PROFILE_SQLITE_H
#define ES_APP_PROFILES_PROFILE_SQLITE_H

#include <sqlite3.h>

#include <cstddef>
#include <string>

namespace ProfileSqlite
{
    inline bool exec(sqlite3* db, const char* sql, std::string& error)
    {
        char* message {nullptr};
        const int status {sqlite3_exec(db, sql, nullptr, nullptr, &message)};
        if (status == SQLITE_OK)
            return true;
        error = message != nullptr ? message : sqlite3_errmsg(db);
        if (message != nullptr)
            sqlite3_free(message);
        return false;
    }

    class Statement
    {
    public:
        Statement() = default;
        ~Statement() { finalize(); }
        Statement(const Statement&) = delete;
        Statement& operator=(const Statement&) = delete;

        bool prepare(sqlite3* db, const char* sql, std::string& error)
        {
            finalize();
            sqlite3_stmt* prepared {nullptr};
            if (sqlite3_prepare_v2(db, sql, -1, &prepared, nullptr) != SQLITE_OK) {
                error = sqlite3_errmsg(db);
                return false;
            }
            mStatement = prepared;
            mDb = db;
            return true;
        }

        bool bindText(const int index, const std::string& value, std::string& error)
        {
            if (sqlite3_bind_text(mStatement, index, value.c_str(), static_cast<int>(value.size()),
                                  SQLITE_TRANSIENT) != SQLITE_OK) {
                error = sqlite3_errmsg(mDb);
                return false;
            }
            return true;
        }

        bool bindNullableText(const int index,
                              const bool present,
                              const std::string& value,
                              std::string& error)
        {
            if (!present) {
                if (sqlite3_bind_null(mStatement, index) != SQLITE_OK) {
                    error = sqlite3_errmsg(mDb);
                    return false;
                }
                return true;
            }
            return bindText(index, value, error);
        }

        bool bindInt(const int index, const int value, std::string& error)
        {
            if (sqlite3_bind_int(mStatement, index, value) != SQLITE_OK) {
                error = sqlite3_errmsg(mDb);
                return false;
            }
            return true;
        }

        // Returns SQLITE_ROW or SQLITE_DONE; on failure returns SQLITE_ERROR and sets `error`.
        int step(std::string& error)
        {
            if (mStatement == nullptr) {
                if (error.empty())
                    error = "the SQLite statement is not prepared";
                return SQLITE_ERROR;
            }
            const int status {sqlite3_step(mStatement)};
            if (status != SQLITE_ROW && status != SQLITE_DONE) {
                error = sqlite3_errmsg(mDb);
                return SQLITE_ERROR;
            }
            return status;
        }

        // Runs a statement that must finish without returning rows.
        bool execute(std::string& error)
        {
            const int status {step(error)};
            if (status == SQLITE_DONE)
                return true;
            if (status == SQLITE_ROW && error.empty())
                error = "the SQLite statement returned an unexpected row";
            return false;
        }

        std::string columnText(const int column) const
        {
            const unsigned char* text {sqlite3_column_text(mStatement, column)};
            if (text == nullptr)
                return std::string {};
            return std::string {reinterpret_cast<const char*>(text),
                                static_cast<std::size_t>(sqlite3_column_bytes(mStatement, column))};
        }

        int columnInt(const int column) const { return sqlite3_column_int(mStatement, column); }

        int changes() const { return mDb != nullptr ? sqlite3_changes(mDb) : 0; }

        sqlite3* db() const { return mDb; }

        sqlite3_stmt* get() const { return mStatement; }

    private:
        void finalize()
        {
            if (mStatement != nullptr) {
                sqlite3_finalize(mStatement);
                mStatement = nullptr;
            }
            mDb = nullptr;
        }

        sqlite3* mDb {nullptr};
        sqlite3_stmt* mStatement {nullptr};
    };

    // An explicit transaction guard: rollback() is called by the destructor if commit() did not
    // happen, and a failed COMMIT rolls back before returning while preserving the commit error.
    class Transaction
    {
    public:
        explicit Transaction(sqlite3* db)
            : mDb {db}
        {
        }
        ~Transaction() { rollback(); }
        Transaction(const Transaction&) = delete;
        Transaction& operator=(const Transaction&) = delete;

        bool begin(std::string& error)
        {
            if (mActive) {
                error = "a transaction is already active";
                return false;
            }
            if (!exec(mDb, "BEGIN IMMEDIATE", error))
                return false;
            mActive = true;
            return true;
        }

        bool commit(std::string& error)
        {
            std::string rollbackError;
            return commit(error, rollbackError);
        }

        // Commits and, on failure, rolls back while keeping the commit failure in `error` and any
        // rollback failure in `rollbackError` for the caller to log separately.
        bool commit(std::string& error, std::string& rollbackError)
        {
            rollbackError.clear();
            if (!mActive) {
                if (error.empty())
                    error = "no transaction is active";
                return false;
            }
            if (!exec(mDb, "COMMIT", error)) {
                rollback(rollbackError);
                return false;
            }
            mActive = false;
            return true;
        }

        void rollback()
        {
            if (!mActive)
                return;
            std::string ignored;
            exec(mDb, "ROLLBACK", ignored);
            mActive = false;
        }

        // Explicit rollback that reports a rollback failure in `error` without overwriting the
        // caller's original failure message (which must live in another variable).
        void rollback(std::string& rollbackError)
        {
            if (!mActive)
                return;
            exec(mDb, "ROLLBACK", rollbackError);
            mActive = false;
        }

        bool active() const { return mActive; }

    private:
        sqlite3* mDb {nullptr};
        bool mActive {false};
    };
} // namespace ProfileSqlite

#endif // ES_APP_PROFILES_PROFILE_SQLITE_H
