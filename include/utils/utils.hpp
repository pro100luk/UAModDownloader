#pragma once

#include <set>
#include <vector>
#include <string>
#include <ctime>

namespace utils {
    std::vector<std::pair<std::string, std::string>> getInstalledGames();
    std::set<std::string> getInstalledTitleIds(); // installed per the application record list (no control data needed)
    uint8_t* getIconFromTitleId(const std::string& titleId);
    std::string removeHtmlTags(const std::string& str);
    std::string getModInstallPath();
    std::string timestamp_to_date(time_t timestamp);
    std::string file_size_to_string(int file_size);
    // Appends a line to sdmc:/config/BOTWModDownloader/debug.log. Never pass tokens here.
    void debugLog(const std::string& msg);
}