#ifndef CONFIG_H
#define CONFIG_H

#include <string>

#include "TimeUtil.h"

/// What can be set in the file quantaserene.conf. See quantaserene.conf.example.
struct Config {
    int dayStart = 7 * 60, dayEnd = 21 * 60;         ///< what the calendars show at least, in minutes
    int officeStart = 7 * 60, officeEnd = 17 * 60;   ///< the office hours of a new schedule
    DateStyle dates;
    bool severalAdministrators = true;
    std::string databasePath;                        ///< where databases are created; empty: ~/.quanta/serene
    int databasePort = 5433;                         ///< of a scheduling database created there
    std::string databaseUrl;                         ///< used if DATABASE_URL is not set
    std::string file;                                ///< where this was read from, or empty

    /// The path with ~ replaced, and the default filled in.
    std::string databaseDirectory() const;
};

/// Reads the text of a configuration file. Throws std::runtime_error, with the line, for
/// anything that is not understood: a misspelt setting must not be ignored silently.
Config parseConfig(const std::string& text, const std::string& file);

/// Finds and reads the file, and applies its date style. Looked for in this order:
/// the file named by QUANTASERENE_CONFIG; quantaserene.conf in ~/.quanta; next to the
/// program; and in /etc, or on Windows in ProgramData\QuantaSerene. None is fine, too.
void loadConfig();

void useConfig(const Config& c);

/// What was loaded, or the defaults.
const Config& config();

/// DATABASE_URL, or the one in the file, or empty.
std::string configuredDatabaseUrl();

#endif
