// QuantaSerene: the web server, which also checks online calendars periodically.

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <thread>

#include "Accounts.h"
#include "CalendarSync.h"
#include "Config.h"
#include "FeedFetcher.h"
#include "Mailer.h"
#include "Platform.h"
#include "Prompt.h"
#include "Schedule.h"
#include "ScheduleDatabase.h"
#include "Text.h"
#include "WebServer.h"

namespace {

std::string env(const char* name, const std::string& fallback = "") {
    const char* v = std::getenv(name);
    return v && *v ? v : fallback;
}

int envNumber(const char* name, int fallback, int low, int high) {
    std::string v = env(name);
    if (v.empty()) return fallback;
    char* end = nullptr;
    long n = std::strtol(v.c_str(), &end, 10);
    if (*end || n < low || n > high) {
        throw std::runtime_error(std::string(name) + " must be a number from " + std::to_string(low) + " to " + std::to_string(high) + ".");
    }
    return static_cast<int>(n);
}

std::string databaseUrl() {
    const std::string url = setup::serverUrl();
    if (url.empty()) {
        throw std::runtime_error("There is no database. Make one with: QuantaSerene create-database\n"
                                 "Or set DATABASE_URL, e.g. postgresql://quantaserene@localhost/quantaserene, or database_url in quantaserene.conf.");
    }
    return url;
}

/// Throws if the database has not been set up with db/quantaserene.sql.
void checkDatabase(Database& db) {
    if (db.query("SELECT to_regclass('administrators') AS t").isNull(0, "t")) {
        throw std::runtime_error("The database is empty. Set it up with db/quantaserene.sql first.");
    }
}

/// `who` is the administrator whose conflicts the account is for: their account or page.
int createAdmin(const std::string& rawName, const std::string& who) {
    std::string name = oneLine(rawName, 100);
    if (name.empty() || name != rawName) throw std::runtime_error("Choose a simple user name.");
    Database db(databaseUrl());
    checkDatabase(db);
    Result r = db.query("SELECT id, name FROM administrators WHERE $1 IN (account, page)", {who});
    if (r.rows() == 0) throw std::runtime_error("There is no administrator with the account or page \"" + who + "\".");
    db.administrator = r.integer(0, "id");
    const std::string password = readSecret("Password for " + name + " (at least 12 characters):");
    if (password.size() < 12 || password.size() > 1000) throw std::runtime_error("The password must have at least 12 characters.");
    setAdminPassword(db, name, password);
    std::cout << name << " can now sign in at /admin, for the schedule of " << r.text(0, "name") << ".\n";
    return 0;
}

int serve() {
    Database db(databaseUrl());
    checkDatabase(db);
    setup::checkAdministrators(static_cast<int>(db.query("SELECT count(*) AS n FROM administrators").integer(0, "n")));
    std::string zone = env("BUSINESS_TZ", db.query("SELECT time_zone FROM settings").text(0, "time_zone"));
    if (zone.empty()) throw std::runtime_error("Set BUSINESS_TZ to your time zone the first time, e.g. America/New_York.");
    setBusinessTimeZone(zone);
    // Stored so that the staff application always agrees with the server.
    db.query("UPDATE settings SET time_zone = $1 WHERE time_zone IS DISTINCT FROM $1", {zone});

    WebConfig config;
    config.businessName = env("BUSINESS_NAME", config.businessName);
    config.secureCookies = env("COOKIE_SECURE", "1") != "0";
    std::istringstream proxies(env("TRUSTED_PROXIES"));
    for (std::string p; std::getline(proxies, p, ',');) if (!trim(p).empty()) config.trustedProxies.push_back(trim(p));
    const int interval = envNumber("SYNC_INTERVAL_SECONDS", 2 * 60 * 60, 30, 86400);
    const bool allowPrivate = env("ALLOW_PRIVATE_FEEDS") == "1";
    MailConfig mail{env("SMTP_URL"), env("SMTP_USER"), env("SMTP_PASSWORD"), env("MAIL_FROM"), config.businessName};
    checkMailConfig(mail);
    db.query("UPDATE settings SET email_enabled = $1", {!mail.url.empty()});
    const std::string host = env("HOST", "127.0.0.1");

    // Started by the Express server: not to be left behind if that is killed.
    platform::prepareToStop(env("STOP_WITH_PARENT") == "1");

    WebServer server(db, config);
    int port = server.bind(host, envNumber("PORT", 8080, 1, 65535));
    std::cout << "Listening on http://" << host << ":" << port << ", checking calendars every " << interval << " seconds. Emails to clients are "
              << (mail.url.empty() ? "off (SMTP_URL is not set)." : "on.") << std::endl;

    std::mutex mutex;
    std::condition_variable wake;
    bool stopping = false;
    std::thread poller([&] {
        std::unique_lock<std::mutex> lock(mutex);
        while (!stopping) {
            lock.unlock();
            try {
                syncDueSources(db, interval, [&](const std::string& url) { return fetchFeed(url, allowPrivate); });
                if (!mail.url.empty()) {
                    sendClientEmails(db, config.businessName, [&](const std::string& to, const std::string& subject, const std::string& text) {
                        sendEmail(mail, to, subject, text);
                    });
                }
            } catch (const std::exception& e) {
                std::cerr << "Background work: " << e.what() << std::endl;
            }
            lock.lock();
            wake.wait_for(lock, std::chrono::seconds(5), [&] { return stopping; });
        }
    });
    std::thread stopper([&server] {
        platform::waitForStop();
        server.stop();
    });

    server.run();
    // Wakes the thread if the server ended by itself; either way it must be done with the
    // server before that is destroyed.
    platform::cancelWaitForStop();
    stopper.join();
    {
        std::lock_guard<std::mutex> lock(mutex);
        stopping = true;
    }
    wake.notify_all();
    poller.join();
    return 0;
}

std::string newPassword(const std::string& account) {
    const std::string password = readSecret("Password for " + account + " (at least 12 characters):");
    if (readSecret("The same again:") != password) throw std::runtime_error("The passwords are not the same. Nothing was added.");
    return password;
}

int createDatabase() {
    const std::string where = setup::createDatabase();
    std::cout << "The scheduling database is in " << where << ", and running. It starts by itself with the server.\n"
                 "Next, add an administrator: QuantaSerene add-administrator ACCOUNT NAME PAGE\n"
                 "e.g. QuantaSerene add-administrator dana \"Dana Reyes\" dana-reyes\n";
    return 0;
}

void signInWith(const std::string& account) {
    std::cout << account << " can now sign in. If the database was made with create-database, with this address:\n"
              << "  DATABASE_URL=postgresql://" << account << ":PASSWORD@localhost:" << config().databasePort << "/schedule\n";
}

}  // namespace

int main(int argc, char** argv) {
    std::string command = argc > 1 ? argv[1] : "serve";
    platform::prepareConsole();
    try {
        if (command != "help" && command != "--help") loadConfig();
        if (command == "create-database" && argc == 2) return createDatabase();
        if (command == "check-database" && argc == 2) {
            Database db(databaseUrl());
            checkDatabase(db);
            std::cout << "The database is there.\n";
            return 0;
        }
        if (command == "start-database" && argc == 2) { setup::startDatabase(); return 0; }
        if (command == "stop-database" && argc == 2) { setup::stopDatabase(); return 0; }
        if (command == "add-staff" && argc == 3) {
            setup::addStaff(argv[2], newPassword(argv[2]));
            signInWith(argv[2]);
            return 0;
        }
        if (command == "add-administrator" && argc == 5) {
            setup::addAdministrator(argv[2], argv[3], argv[4], newPassword(argv[2]));
            signInWith(argv[2]);
            return 0;
        }
        if (command == "serve" && argc <= 2) return serve();
        if (command == "create-admin" && argc == 4) return createAdmin(argv[2], argv[3]);
        std::cout << "Usage: QuantaSerene [serve]             run the web server\n"
                     "       QuantaSerene create-admin NAME ADMINISTRATOR\n"
                     "                                        add a web sign-in for their conflicts, or reset its password\n"
                     "       QuantaSerene create-database     make the scheduling database in database_path (see quantaserene.conf)\n"
                     "       QuantaSerene start-database      or stop-database\n"
                     "       QuantaSerene check-database      whether the scheduling database can be reached\n"
                     "       QuantaSerene add-administrator ACCOUNT NAME PAGE\n"
                     "                                        add an administrator, with office hours from quantaserene.conf\n"
                     "       QuantaSerene add-staff ACCOUNT   add somebody who works for all administrators\n";
        return command == "help" || command == "--help" ? 0 : 2;
    } catch (const std::exception& e) {
        std::cerr << e.what() << std::endl;
        return 1;
    }
}
