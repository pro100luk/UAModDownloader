#include "api/mod.hpp"
#include "api/net.hpp"
#include "utils/utils.hpp"
#include "custom_mod_loader.hpp"
#include "utils/version_check.hpp"

Mod::Mod(const std::string &name, const std::vector<std::string>& imageUrls, const std::string &author, const Game& game): game(game) {
    this->name = name;
    this->imageUrls = imageUrls;
    this->author = author;
}

std::vector<unsigned char> Mod::downloadImage(const int& index) {
    std::vector<unsigned char> buffer;

    net::downloadImage(imageUrls[index], buffer);
       
    if(buffer.size() <= 0) {
        brls::Logger::error("Failed to download image: {}", imageUrls[index]);
        return buffer;
    } 
    imageBuffer = buffer;
    return buffer;
}

void Mod::loadImage(const int& index) {
    std::vector<unsigned char> buffer = imageBuffer;

    if(buffer.size() <= 0) {
        brls::Logger::error("Failed to download image: {}", imageUrls[index]);
        return;
    }
    auto image = new brls::Image();
    image->setImageFromMem(buffer.data(), buffer.size());
    images.push_back(image);
    imageBuffers.push_back(buffer);
    imageBuffer.clear();
}

brls::Image* Mod::getImage(const int& index) {
    return images[index];
}

File::File(const std::string &name, const int &size, const std::string &url, const std::string& modName, const Game& game): game(game) {            
    this->name = name;
    this->size = size;
    this->url = url;
    this->path = fmt::format("sdmc:/config/UAModDownloader/{}", name);
    this->modName = modName;
}

ModList::ModList(Game m_game): game(m_game) {
    load();
}

std::string fixGitHubImageUrl(const std::string& url) {
    std::string fixed = url;
    size_t blobPos = fixed.find("/blob/");
    if (blobPos != std::string::npos) {
        fixed.replace(blobPos, 6, "/raw/");
    }
    return fixed;
}

std::string fixGoogleDriveUrl(const std::string& url) {
    size_t pos = url.find("/file/d/");
    if (pos != std::string::npos) {
        pos += 8;
        size_t endPos = url.find("/", pos);
        if (endPos != std::string::npos) {
            std::string fileId = url.substr(pos, endPos - pos);
            return "https://drive.google.com/uc?export=download&id=" + fileId;
        }
    }
    return url;
}

void ModList::load() {
    brls::Logger::info("========================================");
    brls::Logger::info("ModList::load called");
    brls::Logger::info("Game TID: '{}'", game.getTid());
    brls::Logger::info("========================================");
    
    // --- CUSTOM UKRAINIAN API LOGIC ---
    this->mods.clear();

#ifdef BOTW_BUILD
    if (game.getTid() == "01001F5010DFA000") {
        Mod plaMod("Українська локалізація", {}, "pro100luk", game);
        plaMod.description =
            "Фанатський переклад Pokémon Legends: Arceus українською мовою.\n\n"
            "Файли буде встановлено у:\n"
            "sdmc:/atmosphere/contents/01001F5010DFA000/";

        File plaFile(
            "pla-ukrainian-German.zip",
            0,
            "https://github.com/pro100luk/pk_arceus/releases/download/latest/pla-ukrainian-German.zip",
            "Українська локалізація",
            game
        );
        plaMod.files.push_back(plaFile);
        mods.push_back(plaMod);
        return;
    }

    Mod newMod("Українська локалізація", {}, "спільнота короків", game);
    newMod.description =
        "Фанатський переклад The Legend of Zelda: Breath of the Wild українською мовою.\n\n"
        "Автор: спільнота короків\n\n"
        "Файл буде встановлено у:\n"
        "sdmc:/atmosphere/contents/01007EF00011E000/romfs/Pack/Bootup_EUen.pack";

    File botwFile(
        "Bootup_EUen.pack",
        0,
        "https://raw.githubusercontent.com/jgavrus/BOTW_ua_translate/main/compiled_paks/switch/01007EF00011E000/romfs/Pack/Bootup_EUen.pack",
        "Українська локалізація",
        game
    );
    newMod.files.push_back(botwFile);
    mods.push_back(newMod);
    return;
#endif

    // 1. Build the API URL specifically for this Title ID
    std::string apiUrl = "https://swuk.com.ua/wp-json/custom-api/v1/title-translations?titleId=" + game.getTid();
    brls::Logger::info("Fetching mods from API: {}", apiUrl);

    try {
        // 2. Perform Network Request
        auto response = net::downloadRequest(apiUrl);
        
        if (response.empty() || !response.is_array()) {
            brls::Logger::warning("API returned empty or invalid JSON for TID: {}", game.getTid());
            return;
        }

        brls::Logger::info("Loaded {} translation(s) from API", response.size());
        
        for (const auto& entry : response) {
            // 1. Helper to safely extract strings
            auto getSafeString = [](const nlohmann::json& j, const std::string& key, const std::string& fallback) {
                return (j.contains(key) && j[key].is_string()) ? j[key].get<std::string>() : fallback;
            };

            // 2. Extract Basic Info safely
            std::string authorName = getSafeString(entry, "author_name", "Unknown");
            std::string portAuthor = getSafeString(entry, "port_author", "");
            std::string descriptionText = getSafeString(entry, "description", "No description provided.");
            
            // Construct a display name
            std::string modName = "Ukrainian Translation (" + authorName + ")";
            
            // 3. Create Mod Object
            Mod newMod(modName, {}, authorName, game);
            newMod.port_author = portAuthor;

            // 4. Extract Author ID (Critical for the next screen)
            if (entry.contains("author_id") && entry["author_id"].is_string()) {
                newMod.author_id = entry["author_id"].get<std::string>();
            }

            // 5. Build Description & Metadata
            std::string desc = descriptionText;
            desc += "\n\n--- Інформація ---";
            desc += "\nАвтор перекладу: " + authorName;
            
            if (!portAuthor.empty()) {
                desc += "\nАвтор порту: " + portAuthor;
            }
            
            if (entry.contains("contact") && entry["contact"].is_string()) {
                desc += "\nКонтакт: " + entry["contact"].get<std::string>();
            }
            if (entry.contains("source") && entry["source"].is_string()) {
                desc += "\nДжерело: " + entry["source"].get<std::string>();
            }

            // 6. Version Comparison Logic
            if (entry.contains("game_version") && entry["game_version"].is_string()) {
                std::string modGameVer = entry["game_version"].get<std::string>();
                newMod.game_version = modGameVer;
                
                desc += "\nВерсія гри мода: " + modGameVer;
                desc += "\n\n--- СУМІСНІСТЬ ---";
                
                try {
                    if (version::isGameInstalled(game.getTid())) {
                        std::string installedVer = version::getInstalledGameVersion(game.getTid());
                        if (!installedVer.empty() && installedVer != "0.0.0") {
                            int versionMatch = version::compareVersions(installedVer, modGameVer);
                            if (versionMatch == 0) {
                                desc += "\n Ваша версія гри: " + installedVer + " (Ідеальна відповідність!)";
                            } else if (versionMatch < 0) {
                                desc += "\n Ваша версія гри: " + installedVer + " (Потрібне оновлення)";
                            } else {
                                desc += "\n Ваша версія гри: " + installedVer + " (Новіша за мод)";
                            }
                        } else {
                            desc += "\n Game Installed: Yes (Version Unknown)";
                        }
                    } else {
                        desc += "\n Game Not Installed";
                    }
                } catch (const std::exception& e) {
                    brls::Logger::error("Version check failed: {}", e.what());
                }
                desc += "\n━━━━━━━━━━━━━━━━━━━━━━━━━━━━";
            }
            
            newMod.description = desc;

            // 7. Handle File / Download Link (only if available)
            // No need to load download_url on mod_list view - it will be loaded in preview if needed
            if (entry.contains("download_url") && entry["download_url"].is_string()) {
                std::string downloadUrl = entry["download_url"].get<std::string>();
                
                // Use default values if filename or size are missing/null
                std::string fileName = getSafeString(entry, "download_filename", "translation.zip");
                
                int fileSize = 0;
                if (entry.contains("file_size") && entry["file_size"].is_number()) {
                    fileSize = entry["file_size"].get<int>() * 1024 * 1024;
                }
                
                File file(fileName, fileSize, downloadUrl, modName, game);
                newMod.files.push_back(file);
            }

            mods.push_back(newMod);
        }
    } catch (const std::exception& e) {
        brls::Logger::error("Error loading translations from API: {}", e.what());
        brls::Application::notify("Не вдалося завантажити дані з API.");
    }
}
