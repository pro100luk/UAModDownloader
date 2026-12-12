#include "api/game.hpp"
#include "api/net.hpp"

#include <algorithm>
#include <cctype>

// Define the URL to your JSON database
const std::string DB_URL = "https://swuk.com.ua/wp-json/custom-api/v1/titles";

// Static cache for the DB so we don't download it for every single game instance
static nlohmann::json customDb;
static bool dbLoaded = false;

Game::Game(const std::string& m_title, const std::string& m_tid) {
    title = m_title;
    tid = m_tid;

#ifdef BOTW_BUILD
    translationsFound = true;
    return;
#endif

    // --- STEP 1: Load the Custom DB from the new API ---
    if (!dbLoaded) {
        try {
            // downloadRequest returns the JSON (Array or Object)
            customDb = net::downloadRequest(DB_URL); 
            
            // Check if we got a valid response
            if (!customDb.empty()) {
                dbLoaded = true;
                brls::Logger::info("Successfully loaded Custom Translation DB from API");
            }
        } catch (const std::exception& e) {
            brls::Logger::error("Failed to download Custom DB: {}", e.what());
        }
    }

    // --- STEP 2: Check if this TitleID exists in the Custom DB ---
    // NEW LOGIC: The API returns a direct Array, so we check .is_array() on the root
    if (dbLoaded && customDb.is_array()) {
        // Normalize IDs: trim whitespace and uppercase, so "01008c0016544000 " matches "01008C0016544000"
        auto normalizeTid = [](std::string s) {
            const auto first = s.find_first_not_of(" \t\r\n");
            const auto last = s.find_last_not_of(" \t\r\n");
            s = (first == std::string::npos) ? "" : s.substr(first, last - first + 1);
            std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::toupper(c); });
            return s;
        };
        const std::string wantedTid = normalizeTid(tid);

        // Iterate directly over the root array; a malformed entry is skipped, not fatal for the whole lookup
        for (const auto& modEntry : customDb) {
            try {
                if (!modEntry.is_object() || !modEntry.contains("title_id") || !modEntry["title_id"].is_string())
                    continue;
                if (normalizeTid(modEntry["title_id"].get<std::string>()) != wantedTid)
                    continue;

                if (modEntry.contains("name") && modEntry["name"].is_string()) {
                    title = modEntry["name"].get<std::string>();
                }

                if (modEntry.contains("image_url") && modEntry["image_url"].is_string()) {
                    bannerURL = modEntry["image_url"].get<std::string>();
                }

                translationsFound = true;

                brls::Logger::info("Знайдено українізатори для: {} ({})", title, tid);
                return;
            } catch (const std::exception& e) {
                brls::Logger::error("Error parsing custom DB entry for {}: {}", tid, e.what());
            }
        }
        brls::Logger::warning("TID {} not found in custom DB ({} entries)", tid, customDb.size());
    }
}
