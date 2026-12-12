#pragma once 

#include <string>
#include <borealis.hpp>

class Game {
    public:
        Game(const std::string& title, const std::string& tid);
        Game() {}
        
        std::string getTitle() const { return title; }
        bool hasTranslations() const { return translationsFound; }
        std::string getTid() const { return tid; }
        brls::Image* getIcon() { return icon; }
        std::string getBannerUrl() { return bannerURL; }
    private:
        std::string title;
        std::string bannerURL;
        bool translationsFound = false;
        std::string tid;
        brls::Image* icon;
};