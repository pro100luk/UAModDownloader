#ifndef CUSTOM_MOD_LOADER_HPP
#define CUSTOM_MOD_LOADER_HPP

#include <string>
#include <vector>
#include <fstream>
#include <map>
#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <curl/curl.h>
#include <nlohmann/json.hpp>
#include <borealis.hpp>

namespace CustomModLoader {

struct ModInfo {
    std::string id;
    std::string name;
    std::string description;
    std::string author;
    std::string category;
    std::string game_version;
    std::string translation_version;
    std::string download_url;
    std::string download_filename;
    std::string image_url;
    std::string title_id;
    std::string title_name;
    int file_size;
    std::string updated_date;
    std::vector<std::string> tags;
};

class DataLoader {
private:
    static size_t WriteCallback(void* contents, size_t size, size_t nmemb, std::string* userp) {
        userp->append((char*)contents, size * nmemb);
        return size * nmemb;
    }

public:
    static std::vector<ModInfo> fetchAndParse() {
        std::vector<ModInfo> mods;
        
        // GitHub raw URL - this is important!
        const std::string jsonUrl = "https://swuk.com.ua/wp-json/custom-api/v1/titles";
        
        std::string jsonData;
        CURL* curl = curl_easy_init();
        
        if (curl) {
            curl_easy_setopt(curl, CURLOPT_URL, jsonUrl.c_str());
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &jsonData);
            curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
            curl_easy_setopt(curl, CURLOPT_USERAGENT, "UAModDownloader");

            brls::Logger::info("CustomModLoader: fetching {}", jsonUrl);

            CURLcode res = curl_easy_perform(curl);

            if (res == CURLE_SSL_CACERT || res == CURLE_PEER_FAILED_VERIFICATION) {
                brls::Logger::warning("CustomModLoader: SSL verification failed ({}), retrying without SSL verification", curl_easy_strerror(res));
                jsonData.clear();
                curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
                curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
                res = curl_easy_perform(curl);
            }

            if (res != CURLE_OK) {
                brls::Logger::error("CustomModLoader: curl error: {}", curl_easy_strerror(res));
                curl_easy_cleanup(curl);
                throw std::runtime_error(curl_easy_strerror(res));
            }

            long httpCode = 0;
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
            brls::Logger::info("CustomModLoader: HTTP {}", httpCode);
            curl_easy_cleanup(curl);

            if (httpCode != 200) {
                brls::Logger::error("CustomModLoader: unexpected HTTP {} — aborting", httpCode);
                throw std::runtime_error("HTTP " + std::to_string(httpCode));
            }
        }
        
        // Parse JSON
        nlohmann::json jsonObj;
        try {
            jsonObj = nlohmann::json::parse(jsonData);
        } catch (const nlohmann::json::exception& e) {
            brls::Logger::error("CustomModLoader: JSON parse error: {}", e.what());
            throw std::runtime_error(e.what());
        }

        // Ваш API повертає масив прямо в корені, а не в полі "mods"
        if (jsonObj.is_array()) {
            auto getStr = [](const nlohmann::json& j, const char* key, const std::string& fallback) {
                return (j.contains(key) && j[key].is_string()) ? j[key].get<std::string>() : fallback;
            };

            for (const auto& item : jsonObj) {
                if (!item.is_object()) continue;

                // Normalize title_id to match the console format (trimmed, uppercase hex)
                std::string tid = getStr(item, "title_id", "");
                const auto first = tid.find_first_not_of(" \t\r\n");
                const auto last = tid.find_last_not_of(" \t\r\n");
                tid = (first == std::string::npos) ? "" : tid.substr(first, last - first + 1);
                std::transform(tid.begin(), tid.end(), tid.begin(), [](unsigned char c) { return std::toupper(c); });
                if (tid.empty()) continue;

                ModInfo mod;
                mod.id = tid;
                mod.name = getStr(item, "name", "Unknown Game");
                mod.image_url = getStr(item, "image_url", "");
                mods.push_back(mod);
            }
            brls::Logger::info("CustomModLoader: parsed {} title(s)", mods.size());
        }
        
        return mods;
    }
    
    // Alternative: Load from local cached file
    static std::vector<ModInfo> loadFromFile(const std::string& filepath) {
        std::vector<ModInfo> mods;
        
        try {
            std::ifstream file(filepath);
            if (!file.is_open()) {
                return mods;
            }
            
            nlohmann::json jsonObj;
            file >> jsonObj;
            file.close();
            
            if (jsonObj.contains("mods") && jsonObj["mods"].is_array()) {
                for (const auto& modJson : jsonObj["mods"]) {
                    ModInfo mod;
                    mod.id = modJson.value("id", "");
                    mod.name = modJson.value("name", "");
                    mod.description = modJson.value("description", "");
                    mod.author = modJson.value("author", "");
                    mod.category = modJson.value("category", "");
                    mod.game_version = modJson.value("game_version", "");
                    mod.translation_version = modJson.value("translation_version", "");
                    mod.download_url = modJson.value("download_url", "");
                    mod.image_url = modJson.value("image_url", "");
                    mod.file_size = modJson.value("file_size", 0);
                    mod.updated_date = modJson.value("updated_date", "");
                    
                    if (modJson.contains("tags") && modJson["tags"].is_array()) {
                        for (const auto& tag : modJson["tags"]) {
                            mod.tags.push_back(tag.get<std::string>());
                        }
                    }
                    
                    mods.push_back(mod);
                }
            }
        } catch (const std::exception& e) {
            // Handle error
        }
        
        return mods;
    }
};

} // namespace CustomModLoader

#endif // CUSTOM_MOD_LOADER_HPP