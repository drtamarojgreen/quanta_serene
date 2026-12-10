#include "Database.h"

#include <cstdlib>

int Result::affected() const { return std::atoi(PQcmdTuples(res.get())); }

int Result::column(const char* name) const {
    int c = PQfnumber(res.get(), name);
    if (c < 0) throw DatabaseError(std::string("No such result column: ") + name);
    return c;
}

std::int64_t Result::integer(int row, const char* col) const { return std::atoll(PQgetvalue(res.get(), row, column(col))); }

PGconn* Database::acquire() {
    {
        std::lock_guard<std::mutex> lock(pool->mutex);
        while (!pool->idle.empty()) {
            auto conn = std::move(pool->idle.back());
            pool->idle.pop_back();
            // Notices connections that the server closed while they were pool->idle.
            if (PQconsumeInput(conn.get()) && PQstatus(conn.get()) == CONNECTION_OK) return conn.release();
        }
    }
    PGconn* conn = PQconnectdb(pool->url.c_str());
    if (PQstatus(conn) != CONNECTION_OK) {
        std::string why = PQerrorMessage(conn);
        PQfinish(conn);
        throw DatabaseError("Cannot connect to the database: " + why);
    }
    PQsetNoticeProcessor(conn, [](void*, const char*) {}, nullptr);
    PQsetClientEncoding(conn, "UTF8");
    return conn;
}

void Database::release(PGconn* conn) {
    if (PQstatus(conn) != CONNECTION_OK || PQtransactionStatus(conn) != PQTRANS_IDLE) {
        PQfinish(conn);
        return;
    }
    std::lock_guard<std::mutex> lock(pool->mutex);
    pool->idle.emplace_back(conn);
}

static Result check(PGconn* conn, PGresult* raw) {
    Result result(raw);
    ExecStatusType status = PQresultStatus(raw);
    if (status != PGRES_COMMAND_OK && status != PGRES_TUPLES_OK) throw DatabaseError(PQerrorMessage(conn));
    return result;
}

Database::Transaction::Transaction(Database& db) : db(db), conn(db.acquire()) {
    try {
        script("BEGIN");
    } catch (...) {
        db.release(conn);
        throw;
    }
}

Database::Transaction::~Transaction() {
    if (open) PQclear(PQexec(conn, "ROLLBACK"));
    db.release(conn);
}

Result Database::Transaction::query(const std::string& sql, const std::vector<Param>& params) {
    std::vector<const char*> values;
    for (const auto& p : params) values.push_back(p.value ? p.value->c_str() : nullptr);
    return check(conn, PQexecParams(conn, sql.c_str(), static_cast<int>(values.size()), nullptr, values.data(), nullptr, nullptr, 0));
}

void Database::Transaction::script(const std::string& sql) { check(conn, PQexec(conn, sql.c_str())); }

void Database::Transaction::commit() {
    script("COMMIT");
    open = false;
}

Result Database::query(const std::string& sql, const std::vector<Param>& params) {
    Transaction tx(*this);
    Result r = tx.query(sql, params);
    tx.commit();
    return r;
}

void Database::execute(const std::string& sql) {
    PGconn* conn = acquire();
    PGresult* result = PQexec(conn, sql.c_str());
    try {
        check(conn, result);
    } catch (...) {
        release(conn);
        throw;
    }
    release(conn);
}
