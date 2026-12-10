#ifndef SCHEDULEDATABASE_H
#define SCHEDULEDATABASE_H

#include <string>

/// Setting up the scheduling database from the program, instead of with psql. It is created
/// in the directory that the configuration gives, with office hours from there too.
namespace setup {

/// Creates it, with a login for the web server. Returns its directory.
std::string createDatabase();
void startDatabase();
void stopDatabase();

/// What the web server connects to: DATABASE_URL, database_url in the configuration, or the
/// database created here, which is started if necessary. Empty if there is none of them.
std::string serverUrl();

/// Adds an account, which signs in with the password. For a database created here; or for
/// another one, if `serverUrl()` belongs to somebody who may add accounts.
void addStaff(const std::string& account, const std::string& password);
void addAdministrator(const std::string& account, const std::string& name, const std::string& page, const std::string& password);

/// Throws if the configuration says that there is one administrator, and there are more.
void checkAdministrators(int count);

}  // namespace setup

#endif
