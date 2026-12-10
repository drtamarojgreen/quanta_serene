#include "Config.h"

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <stdexcept>
#include <vector>

#include "Platform.h"
#include "Text.h"

namespace {

Config current;

int minutes(const std::string& value) {
    const std::string padded = value.size() == 4 && value[1] == ':' ? "0" + value : value;
    const auto m = parseClock(padded);
    if (!m) throw std::runtime_error("give a time of the day as 07:00 or 21:30");
    return *m;
}

}  // namespace

std::string Config::databaseDirectory() const {
    std::string path = databasePath.empty() ? "~/.quanta/serene" : databasePath;
    if (path == "~" || path.compare(0, 2, "~/") == 0 || path.compare(0, 2, "~\\") == 0) path = platform::homeDirectory() + path.substr(1);
    while (path.size() > 1 && (path.back() == '/' || path.back() == '\\')) path.pop_back();
    return path;
}

Config parseConfig(const std::string& text, const std::string& file) {
    Config c;
    c.file = file;
    std::set<std::string> seen;
    std::istringstream in(text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? text.substr(3) : text);  // Windows editors add a mark
    int number = 0;
    for (std::string raw; std::getline(in, raw);) {
        ++number;
        const std::string line = trim(raw);
        if (line.empty() || line[0] == '#' || line[0] == ';' || (line[0] == '[' && line.back() == ']')) continue;
        try {
            const size_t equals = line.find('=');
            if (equals == std::string::npos) throw std::runtime_error("a setting has the form name = value");
            const std::string name = lower(trim(line.substr(0, equals)));
            std::string value = trim(line.substr(equals + 1));
            if (value.size() >= 2 && (value[0] == '"' || value[0] == '\'') && value.back() == value[0]) value = value.substr(1, value.size() - 2);
            if (!seen.insert(name).second) throw std::runtime_error(name + " is set twice");
            if (value.empty()) continue;  // the default

            if (name == "day_start") c.dayStart = minutes(value);
            else if (name == "day_end") c.dayEnd = minutes(value);
            else if (name == "office_start") c.officeStart = minutes(value);
            else if (name == "office_end") c.officeEnd = minutes(value);
            else if (name == "date_format") {
                if (!DateStyle::named(lower(value))) throw std::runtime_error("date_format is us, european or iso");
                const DateStyle chosen = *DateStyle::named(lower(value));
                // Patterns and the clock may come before it in the file.
                if (!seen.count("date_short")) c.dates.shortDate = chosen.shortDate;
                if (!seen.count("date_medium")) c.dates.mediumDate = chosen.mediumDate;
                if (!seen.count("date_long")) c.dates.longDate = chosen.longDate;
                if (!seen.count("date_numeric")) c.dates.numericDate = chosen.numericDate;
                if (!seen.count("time_format")) c.dates.clock24 = chosen.clock24;
                c.dates.dayFirst = chosen.dayFirst;
            }
            else if (name == "date_short" || name == "date_medium" || name == "date_long" || name == "date_numeric") {
                DateStyle::check(value);
                (name == "date_short" ? c.dates.shortDate : name == "date_medium" ? c.dates.mediumDate : name == "date_long" ? c.dates.longDate : c.dates.numericDate) = value;
            }
            else if (name == "time_format") {
                if (value != "12" && value != "24") throw std::runtime_error("time_format is 12 or 24");
                c.dates.clock24 = value == "24";
            }
            else if (name == "administrators") {
                if (lower(value) != "one" && lower(value) != "several") throw std::runtime_error("administrators is one or several");
                c.severalAdministrators = lower(value) == "several";
            }
            else if (name == "database_path") {
                const bool absolute = value[0] == '/' || value[0] == '~' || (value.size() > 2 && value[1] == ':' && (value[2] == '/' || value[2] == '\\'));
                if (!absolute) throw std::runtime_error("database_path is a complete path, or begins with ~");
                c.databasePath = value;
            }
            else if (name == "database_port") {
                char* end = nullptr;
                const long port = std::strtol(value.c_str(), &end, 10);
                if (*end || port < 1 || port > 65535) throw std::runtime_error("database_port is a number from 1 to 65535");
                c.databasePort = static_cast<int>(port);
            }
            else if (name == "database_url") c.databaseUrl = value;
            else throw std::runtime_error("there is no setting called " + name);
        } catch (const std::runtime_error& e) {
            throw std::runtime_error(file + ", line " + std::to_string(number) + ": " + e.what() + ".");
        }
    }
    if (c.dayStart % 60 || c.dayEnd % 60) throw std::runtime_error(file + ": day_start and day_end are full hours.");
    if (c.dayEnd <= c.dayStart) throw std::runtime_error(file + ": day_end is not after day_start.");
    if (c.officeEnd <= c.officeStart) throw std::runtime_error(file + ": office_end is not after office_start.");
    return c;
}

void loadConfig() {
    std::vector<std::string> files;
    const char* named = std::getenv("QUANTASERENE_CONFIG");
    if (named && *named) {
        files = {named};
    } else {
        try { files.push_back(platform::homeDirectory() + "/.quanta/quantaserene.conf"); } catch (const std::exception&) {}
        if (!platform::programDirectory().empty()) files.push_back(platform::programDirectory() + "/quantaserene.conf");
        files.push_back(platform::systemConfigDirectory() + "/quantaserene.conf");
    }
    for (const auto& f : files) {
        std::ifstream in(platform::toPath(f), std::ios::binary);
        if (!in) continue;
        return useConfig(parseConfig(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()), f));
    }
    if (named && *named) throw std::runtime_error("Cannot read the configuration file " + std::string(named) + ".");
}

void useConfig(const Config& c) {
    current = c;
    setDateStyle(c.dates);
}

const Config& config() { return current; }

std::string configuredDatabaseUrl() {
    const char* url = std::getenv("DATABASE_URL");
    return url && *url ? url : current.databaseUrl;
}
