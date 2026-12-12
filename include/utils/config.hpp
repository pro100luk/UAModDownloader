#pragma once

#include <nlohmann/json.hpp>
#include <string>

namespace cfg {
    class Config {
        public:
            Config();

            bool getWireframe() { return wireframe; }
        private:
            void loadConfig();
            void parseConfig();

            nlohmann::json config;
            bool wireframe;
    };
}