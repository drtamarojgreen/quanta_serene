#include "Activity.h"

#include "Text.h"

void logActivity(Database db, const std::string& application, const std::string& action, int entryId, const std::string& detail, const std::string& account) {
    const Param entry = entryId ? Param(entryId) : Param(nullptr);
    if (account.empty()) {
        db.query("INSERT INTO activity_log (application, action, administrator_id, entry_id, detail) VALUES ($1, $2, $3, $4, $5)",
                 {application, action, db.administrator, entry, oneLine(detail, 500)});
    } else {
        db.query("INSERT INTO activity_log (application, action, administrator_id, entry_id, detail, account) VALUES ($1, $2, $3, $4, $5, $6)",
                 {application, action, db.administrator, entry, oneLine(detail, 500), account});
    }
}

std::vector<Activity> readActivity(Database& db, int days, const std::string& who, int entryId, int limit) {
    Result r = db.query(R"(
        SELECT extract(epoch FROM at)::bigint AS at, account, application, action, detail, entry_id FROM activity_log
        WHERE administrator_id = $1 AND at > now() - make_interval(days => $2::int) AND ($3::text = '' OR account = $3) AND ($4::int = 0 OR entry_id = $4)
        ORDER BY id DESC LIMIT $5)", {db.administrator, days, who, entryId, limit});
    std::vector<Activity> out;
    for (int i = 0; i < r.rows(); ++i) {
        out.push_back({r.integer(i, "at"), r.text(i, "account"), r.text(i, "application"), r.text(i, "action"), r.text(i, "detail"),
                       static_cast<int>(r.integer(i, "entry_id"))});
    }
    return out;
}
