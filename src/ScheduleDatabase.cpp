#include "ScheduleDatabase.h"

#include <filesystem>
#include <fstream>
#include <memory>

#include "Config.h"
#include "Crypto.h"
#include "Database.h"
#include "LocalPostgres.h"
#include "Platform.h"
#include "Schedule.h"
#include "Text.h"

extern const char kScheduleSql[];

namespace setup {

namespace {

LocalPostgres local() { return LocalPostgres(config().databaseDirectory(), "schedule", config().databasePort); }
std::string passwordFile() { return config().databaseDirectory() + "/schedule.web"; }

LocalPostgres existing() {
    LocalPostgres db = local();
    if (!db.exists()) throw UserError("There is no scheduling database in " + config().databaseDirectory() + ". It is made with: QuantaSerene create-database");
    return db;
}

/// Somebody who may add accounts.
Database owner() {
    if (!configuredDatabaseUrl().empty()) return Database(configuredDatabaseUrl());
    LocalPostgres db = existing();
    db.start();
    return Database(db.url());
}

std::string literal(const std::string& s) {
    std::string out = "E'";
    for (char c : s) { if (c == '\'' || c == '\\') out += c; out += c; }
    return out + "'";
}

void addAccount(Database::Transaction& tx, const std::string& account, const std::string& role, const std::string& password) {
    // Names that need no quotation marks anywhere, also not in addresses.
    bool plain = !account.empty() && account.size() <= 60 && account[0] >= 'a' && account[0] <= 'z' && account.compare(0, 3, "pg_") != 0;
    for (char c : account) plain = plain && ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_');
    if (!plain) throw UserError("An account is a name of small letters and digits, such as dana.");
    if (password.size() < 12 || password.size() > 200) throw UserError("The password must have at least 12 characters.");
    if (tx.query("SELECT 1 FROM pg_roles WHERE rolname = $1", {account}).rows()) throw UserError("There is already an account called " + account + ".");
    tx.script("SET LOCAL password_encryption = 'scram-sha-256'");
    tx.script("CREATE ROLE \"" + account + "\" LOGIN IN ROLE " + role + " PASSWORD " + literal(password));
}

}  // namespace

std::string createDatabase() {
    LocalPostgres db = local();
    if (std::filesystem::exists(platform::toPath(passwordFile()))) throw UserError("There is already a scheduling database in " + config().databaseDirectory() + ".");
    db.create();
    db.start();
    Database own(db.url());
    const std::string password = randomToken();
    {
        Database::Transaction tx(own);
        tx.script(kScheduleSql);
        addAccount(tx, "web", "quantaserene_server", password);
        // The file is what says that everything is there.
        platform::writePrivateFile(passwordFile(), password + "\n", true);
        try {
            tx.commit();
        } catch (...) {
            std::filesystem::remove(platform::toPath(passwordFile()));
            throw;
        }
    }
    return config().databaseDirectory();
}

void startDatabase() { existing().start(); }
void stopDatabase() { existing().stop(); }

std::string serverUrl() {
    if (!configuredDatabaseUrl().empty()) return configuredDatabaseUrl();
    LocalPostgres db = local();
    std::ifstream in(platform::toPath(passwordFile()));
    std::string password;
    if (!std::getline(in, password) || !db.exists()) return "";
    db.start();
    return db.urlFor("web", password);
}

void addStaff(const std::string& account, const std::string& password) {
    Database db = owner();
    Database::Transaction tx(db);
    addAccount(tx, account, "quantaserene_staff", password);
    tx.commit();
}

void addAdministrator(const std::string& account, const std::string& rawName, const std::string& page, const std::string& password) {
    const std::string name = oneLine(rawName, 100);
    if (name.empty()) throw UserError("Give the name that clients know them by.");
    bool plain = !page.empty() && page.size() <= 50 && page[0] != '-' && page != "admin" && page != "request";
    for (char c : page) plain = plain && ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-');
    if (!plain) throw UserError("The address of a booking page has small letters, digits and hyphens, such as dana-reyes.");
    Database db = owner();
    Database::Transaction tx(db);
    tx.script("LOCK TABLE administrators IN SHARE ROW EXCLUSIVE MODE");
    if (!config().severalAdministrators && tx.query("SELECT 1 FROM administrators").rows()) {
        throw UserError("There is already an administrator, and the configuration says that there is one. For more, set: administrators = several");
    }
    if (tx.query("SELECT 1 FROM administrators WHERE page = $1", {page}).rows()) throw UserError("There is already a booking page called " + page + ".");
    addAccount(tx, account, "quantaserene_admin", password);
    tx.query("SELECT add_administrator($1, $2, $3, $4, $5)", {account, name, page, config().officeStart, config().officeEnd});
    tx.commit();
}

void checkAdministrators(int count) {
    if (config().severalAdministrators || count <= 1) return;
    throw UserError("The configuration says that there is one administrator, but there are " + std::to_string(count) + ". Set administrators = several in " +
                    (config().file.empty() ? std::string("quantaserene.conf") : config().file) + ".");
}

}  // namespace setup
