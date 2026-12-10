#ifndef DATABASE_H
#define DATABASE_H

#include <libpq-fe.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

struct DatabaseError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class Result {
public:
    explicit Result(PGresult* r) : res(r, PQclear) {}
    int rows() const { return PQntuples(res.get()); }
    int affected() const;
    bool isNull(int row, const char* col) const { return PQgetisnull(res.get(), row, column(col)); }
    std::string text(int row, const char* col) const { return PQgetvalue(res.get(), row, column(col)); }
    std::int64_t integer(int row, const char* col) const;  ///< 0 if null
    bool boolean(int row, const char* col) const { return text(row, col) == "t"; }

private:
    int column(const char* name) const;
    std::shared_ptr<PGresult> res;
};

/// A query parameter. Values are always sent separately from the SQL text.
struct Param {
    std::optional<std::string> value;
    Param(std::nullptr_t) {}
    Param(const char* s) : value(s) {}
    Param(const std::string& s) : value(s) {}
    Param(int v) : value(std::to_string(v)) {}
    Param(long v) : value(std::to_string(v)) {}
    Param(long long v) : value(std::to_string(v)) {}
    Param(bool v) : value(v ? "t" : "f") {}
};

class Database {
public:
    explicit Database(const std::string& url) : pool(std::make_shared<Pool>()) { pool->url = url; }

    /// Whose schedule is worked on. Everything that reads or changes a schedule keeps to it.
    int administrator = 1;
    /// The same database, for working on another schedule. Shares the connections.
    Database on(int administrator) const {
        Database other(*this);
        other.administrator = administrator;
        return other;
    }

    /// A pooled connection with an open transaction, rolled back unless committed.
    class Transaction {
    public:
        explicit Transaction(Database& db);
        ~Transaction();
        Transaction(const Transaction&) = delete;
        Transaction& operator=(const Transaction&) = delete;
        Result query(const std::string& sql, const std::vector<Param>& params = {});
        void script(const std::string& sql);
        void commit();
        int administrator() const { return db.administrator; }

    private:
        Database& db;
        PGconn* conn;
        bool open = true;
    };

    /// Runs one statement in its own transaction.
    Result query(const std::string& sql, const std::vector<Param>& params = {});
    /// Runs a statement that cannot be in a transaction, such as CREATE DATABASE.
    void execute(const std::string& sql);

private:
    friend class Transaction;
    struct Closer { void operator()(PGconn* c) const { PQfinish(c); } };
    PGconn* acquire();
    void release(PGconn* conn);

    struct Pool {
        std::string url;
        std::mutex mutex;
        std::vector<std::unique_ptr<PGconn, Closer>> idle;
    };
    std::shared_ptr<Pool> pool;
};

#endif
