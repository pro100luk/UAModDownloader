#pragma once

#include <string>
#include <vector>
#include <borealis.hpp>

#include "api/game.hpp"

class File {
    public:
        File(const std::string &name, const int &size, const std::string &url, const std::string& modName, const Game& game);
        
        // Getters
        std::string getPath() { return path; }
        std::string getName() { return name; }
        std::string getUrl() { return url; }
        int getSize() { return size; }
        Game getGame() { return game; }
        std::string getModName() { return modName; }
        
        // Version getters and setters
        std::string getGameVersion() { return game_version; }
        std::string getTranslationVersion() { return translation_version; }
        void setGameVersion(const std::string& ver) { game_version = ver; }
        void setTranslationVersion(const std::string& ver) { translation_version = ver; }

        std::string name;
        int size;
        std::string url;
        std::string path;
        const Game& game;
        std::string modName;
        
        // Version information for custom mods
        std::string game_version;
        std::string translation_version;
};

class Mod {
    public:
        Mod(const std::string &name, const std::vector<std::string>& imageUrls, const std::string &author, const Game& game);

        brls::Image* getImage(const int& index);
        std::vector<unsigned char> getImageBuffer(const int& index) { return imageBuffers[index]; }

        // UI handling
        std::vector<unsigned char> downloadImage(const int& index);
        void loadImage(const int& index);

        // Standard Getters
        const Game& getGame() const { return this->game; }
        std::string getName() { return name; }
        std::string getDescription() { return description; }
        std::vector<File> getFiles() { return files; }
        std::vector<std::string> getImagesUrl() { return imageUrls; }
        std::string getAuthor() { return author; }

        // --- PUBLIC MEMBERS FOR CUSTOM MOD DATA ---
        // These need to be public so ModList can populate them and ModPreview can read them
        std::string description;           
        std::vector<File> files;             
        std::vector<std::string> imageUrls; 
        std::string author_id;
        std::string port_author;
        std::string game_version;
        
    private:
        std::string name;
        std::string author;
        const Game& game;

        std::vector<brls::Image*> images;
        std::vector<std::vector<unsigned char>> imageBuffers;
        std::vector<unsigned char> imageBuffer;

        // Allows ModList to handle the "custom loading" logic safely
        friend class ModList;
};  

class ModList {
    public:
        ModList(Game game);
        std::vector<Mod> getMods() { return mods; }
        
    private:
        void load();
        
        std::vector<Mod> mods;
        Game game;
};
