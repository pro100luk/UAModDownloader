#include "api/net.hpp"
#include "utils/progress_event.hpp"
#include "utils/utils.hpp"
#include <regex>
#include <fmt/format.h>

#include <curl/curl.h>
#include <borealis.hpp>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <array>
#include <cstring>

#include <webp/decode.h>
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb/stb_image_write.h>

namespace net {
    std::chrono::_V2::steady_clock::time_point time_old;
    double dlold;

    bool checkConnection() {
        brls::Logger::info("checkConnection: checking internet connectivity...");

        auto curl = curl_easy_init();
        if (!curl) {
            brls::Logger::error("checkConnection: failed to initialize curl");
            return false;
        }

        curl_easy_setopt(curl, CURLOPT_URL, "http://connectivitycheck.gstatic.com/generate_204");
        curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);

        auto res = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
        curl_easy_cleanup(curl);

        if (res != CURLE_OK) {
            brls::Logger::error("checkConnection: curl error: {}", curl_easy_strerror(res));
            return false;
        }

        brls::Logger::info("checkConnection: HTTP {}, connected={}", httpCode, httpCode == 204);
        return httpCode == 204;
    }

    size_t WriteCallback(void* content, size_t size, size_t nmemb, std::string* buffer) {
        buffer->append((char*)content, size * nmemb);
        return size * nmemb;
    }

    nlohmann::json downloadRequest(std::string url) {
        auto curl = curl_easy_init();

        brls::Logger::debug("Requesting: " + url);
        if(!curl) {
            brls::Logger::error("Failed to initialize curl");
            return nlohmann::json();
        }

        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);

        std::string response;

        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
        curl_easy_setopt(curl, CURLOPT_USERAGENT, "UAModDownloader");
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);

        auto res = curl_easy_perform(curl);

        nlohmann::json json;

        if (res != CURLE_OK) {
            brls::Logger::error("downloadRequest: curl error: {}", curl_easy_strerror(res));
        } else {
            long httpCode = 0;
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
            brls::Logger::debug("downloadRequest: HTTP {}", httpCode);

            if (httpCode != 200) {
                brls::Logger::error("downloadRequest: unexpected HTTP {}", httpCode);
            } else {
                try {
                    json = nlohmann::json::parse(response);
                } catch (const std::exception& e) {
                    brls::Logger::error("downloadRequest: JSON parse error: {}", e.what());
                }
            }
        }

        curl_easy_cleanup(curl);

        return json;
    }

    size_t WriteCallbackImage(char* ptr, size_t size, size_t nmemb, void* userdata) {
        if (ProgressEvent::instance().getInterupt()) {
            return 0;
        }
        std::vector<unsigned char>* buffer = static_cast<std::vector<unsigned char>*>(userdata);
        size_t total_size = size * nmemb;
        buffer->insert(buffer->end(), ptr, ptr + total_size);
        return total_size;
    }

    // Callback to capture the HTML response into a string
    static size_t WriteCallbackString(void* contents, size_t size, size_t nmemb, std::string* output) {
        output->append((char*)contents, size * nmemb);
        return size * nmemb;
    }

    std::string resolveGoogleDriveUrl(const std::string& url) {
        // Extract file ID from URL
        std::string fileId;

        // Handle formats:
        // https://drive.google.com/uc?export=download&id=FILE_ID
        // https://drive.google.com/file/d/FILE_ID/view
        // https://drive.usercontent.google.com/download?id=FILE_ID
        auto idPos = url.find("id=");
        if (idPos != std::string::npos) {
            fileId = url.substr(idPos + 3);
            auto endPos = fileId.find_first_of("&/");
            if (endPos != std::string::npos)
                fileId = fileId.substr(0, endPos);
        } else {
            auto dPos = url.find("/d/");
            if (dPos != std::string::npos) {
                fileId = url.substr(dPos + 3);
                auto endPos = fileId.find('/');
                if (endPos != std::string::npos)
                    fileId = fileId.substr(0, endPos);
            }
        }

        if (fileId.empty()) {
            brls::Logger::error("Could not extract Google Drive file ID from URL");
            return "";
        }

        brls::Logger::debug("Extracted Google Drive file ID: {}", fileId);

        // --- First request: fetch the warning page to extract UUID ---
        std::string warningPageUrl = "https://drive.google.com/uc?export=download&id=" + fileId;
        std::string responseHtml;

        auto curl = curl_easy_init();
        if (!curl) return "";

        curl_easy_setopt(curl, CURLOPT_URL, warningPageUrl.c_str());
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
        curl_easy_setopt(curl, CURLOPT_COOKIEFILE, "");  // Enable cookie engine
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallbackString);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &responseHtml);

        auto res = curl_easy_perform(curl);
        curl_easy_cleanup(curl);

        if (res != CURLE_OK) {
            brls::Logger::error("Failed to fetch Google Drive warning page: {}", curl_easy_strerror(res));
            return "";
        }

        // --- Extract UUID from the HTML response ---
        // Looking for: name="uuid" value="XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX"
        std::string uuid;
        auto uuidPos = responseHtml.find("name=\"uuid\"");
        if (uuidPos != std::string::npos) {
            auto valuePos = responseHtml.find("value=\"", uuidPos);
            if (valuePos != std::string::npos) {
                valuePos += 7; // skip 'value="'
                auto endPos = responseHtml.find("\"", valuePos);
                if (endPos != std::string::npos)
                    uuid = responseHtml.substr(valuePos, endPos - valuePos);
            }
        }

        if (uuid.empty()) {
            // No virus warning page — file is small enough, direct download works
            brls::Logger::debug("No UUID found, using direct download URL");
            return "https://drive.usercontent.google.com/download?id=" + fileId + "&export=download&confirm=t";
        }

        brls::Logger::debug("Extracted UUID: {}", uuid);

        // --- Build the final confirmed download URL ---
        return "https://drive.usercontent.google.com/download?id=" + fileId +
               "&export=download&confirm=t&uuid=" + uuid;
    }

    // nanovg's stb_image has no WebP support, so decode WebP with libwebp and
    // re-encode as PNG, which borealis can load.
    static void pngWriteCallback(void* ctx, void* data, int size) {
        auto* out = static_cast<std::vector<unsigned char>*>(ctx);
        auto* bytes = static_cast<unsigned char*>(data);
        out->insert(out->end(), bytes, bytes + size);
    }

    static void convertWebpToPng(std::vector<unsigned char>& buffer) {
        if (buffer.size() < 12 || memcmp(buffer.data(), "RIFF", 4) != 0 || memcmp(buffer.data() + 8, "WEBP", 4) != 0)
            return;

        int width = 0, height = 0;
        uint8_t* rgba = WebPDecodeRGBA(buffer.data(), buffer.size(), &width, &height);
        if (!rgba) {
            brls::Logger::error("Failed to decode WebP image");
            return;
        }

        std::vector<unsigned char> png;
        int ok = stbi_write_png_to_func(pngWriteCallback, &png, width, height, 4, rgba, width * 4);
        WebPFree(rgba);

        if (ok && !png.empty())
            buffer = std::move(png);
        else
            brls::Logger::error("Failed to re-encode WebP image as PNG");
    }

    void downloadImage(const std::string& url, std::vector<unsigned char>& buffer) {
        auto curl = curl_easy_init();

        brls::Logger::debug("Downloading image: {}", url);
        if(!curl) {
            brls::Logger::error("Failed to initialize curl");
            return;
        }

        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallbackImage);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buffer);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
        curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 120000L);

        auto res = curl_easy_perform(curl);
        if(res != CURLE_OK)
            brls::Logger::error(curl_easy_strerror(res));
        curl_easy_cleanup(curl);

        convertWebpToPng(buffer);
    }

    // Ring-buffer async writer — pre-allocates POOL_SIZE slots of SLOT_SIZE bytes once,
    // then reuses them forever. No heap alloc/dealloc per chunk, so no fragmentation.
    struct AsyncWriter {
        static constexpr size_t SLOT_SIZE = 524288; // must match CURLOPT_BUFFERSIZE
        static constexpr size_t POOL_SIZE = 4;

        FILE* fp;
        bool done = false;
        bool writeError = false;

        struct Slot { std::vector<char> buf; size_t used = 0; };
        std::array<Slot, POOL_SIZE> pool;
        size_t readIdx  = 0;
        size_t writeIdx = 0;
        size_t count    = 0; // number of filled slots

        std::mutex mtx;
        std::condition_variable cv_data;
        std::condition_variable cv_space;
        std::thread writerThread;

        explicit AsyncWriter(FILE* f) : fp(f) {
            for (auto& slot : pool)
                slot.buf.resize(SLOT_SIZE);
            writerThread = std::thread([this] { run(); });
        }

        // Called from curl thread — blocks if all slots are full (backpressure)
        bool push(const char* data, size_t n) {
            std::unique_lock<std::mutex> lock(mtx);
            cv_space.wait(lock, [this] { return count < POOL_SIZE || done; });
            if (done) return false;
            auto& slot = pool[writeIdx];
            std::memcpy(slot.buf.data(), data, n);
            slot.used = n;
            writeIdx = (writeIdx + 1) % POOL_SIZE;
            ++count;
            cv_data.notify_one();
            return true;
        }

        void finish() {
            { std::lock_guard<std::mutex> lock(mtx); done = true; }
            cv_data.notify_one();
            cv_space.notify_all();
            writerThread.join();
        }

    private:
        void run() {
            while (true) {
                size_t idx, sz;
                {
                    std::unique_lock<std::mutex> lock(mtx);
                    cv_data.wait(lock, [this] { return count > 0 || done; });
                    if (count == 0) break;
                    idx = readIdx;
                    sz  = pool[readIdx].used;
                    // count not decremented yet — keeps producer from overwriting this slot
                }
                fwrite(pool[idx].buf.data(), 1, sz, fp);
                {
                    std::lock_guard<std::mutex> lock(mtx);
                    readIdx = (readIdx + 1) % POOL_SIZE;
                    --count;
                }
                cv_space.notify_one();
            }
        }
    };

    size_t WriteCallbackFile(void* ptr, size_t size, size_t nmemb, AsyncWriter* writer) {
        if (ProgressEvent::instance().getInterupt()) {
            return 0;  // Return 0 to abort the transfer
        }
        size_t total = size * nmemb;
        return writer->push(static_cast<char*>(ptr), total) ? total : 0;
    }

    int downloadFileProgress(void* p, curl_off_t dltotal, curl_off_t dlnow, curl_off_t ultotal, curl_off_t ulnow) {
        if (ProgressEvent::instance().getInterupt()) {
            return 1;  // Return non-zero to abort the transfer
        }

        if (dltotal <= 0) return 0;

        double progress = (double)dlnow / (double)dltotal;
        int counter = (int)(progress * ProgressEvent::instance().getMax());
        ProgressEvent::instance().setStep(std::min(ProgressEvent::instance().getMax() - 1, counter));
        ProgressEvent::instance().setNow((double)dlnow);
        ProgressEvent::instance().setTotalCount((double)dltotal);
        auto time_now = std::chrono::steady_clock::now();
        double elapsed_time = ((std::chrono::duration<double>)(time_now - time_old)).count();
        if (elapsed_time > 1.2f) {
            ProgressEvent::instance().setSpeed(((double)dlnow - dlold) / elapsed_time);
            dlold = (double)dlnow;
            time_old = time_now;
        }

        return 0;
    }

    // For private repos a github.com/<o>/<r>/releases/download/<tag>/<name> URL does not accept API tokens.
    // Resolve it through the REST API to the asset URL (downloaded with Accept: application/octet-stream).
    static std::string resolveGithubReleaseAsset(const std::string& url, const std::string& token) {
        static const std::regex re("^https://github\\.com/([^/]+)/([^/]+)/releases/download/([^/]+)/([^/?]+)$");
        std::smatch m;
        if (!std::regex_match(url, m, re)) return "";

        std::string apiUrl = fmt::format("https://api.github.com/repos/{}/{}/releases/tags/{}", m[1].str(), m[2].str(), m[3].str());
        utils::debugLog("GitHub: resolving release asset via " + apiUrl);

        auto curl = curl_easy_init();
        if (!curl) return "";
        std::string body;
        struct curl_slist* headers = nullptr;
        headers = curl_slist_append(headers, ("Authorization: token " + token).c_str());
        headers = curl_slist_append(headers, "Accept: application/vnd.github+json");
        headers = curl_slist_append(headers, "User-Agent: UAModDownloader");
        curl_easy_setopt(curl, CURLOPT_URL, apiUrl.c_str());
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
        auto res = curl_easy_perform(curl);
        long code = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);

        if (res != CURLE_OK || code != 200) {
            utils::debugLog(fmt::format("GitHub: release lookup failed: curl={} http={} body={}",
                curl_easy_strerror(res), code, body.substr(0, 300)));
            return "";
        }

        try {
            auto j = nlohmann::json::parse(body);
            for (const auto& a : j["assets"]) {
                if (a.value("name", "") == m[4].str() && a.contains("url")) {
                    std::string assetUrl = a["url"].get<std::string>();
                    utils::debugLog("GitHub: asset found: " + assetUrl);
                    return assetUrl;
                }
            }
            utils::debugLog("GitHub: asset '" + m[4].str() + "' not found in release");
        } catch (const std::exception& e) {
            utils::debugLog(std::string("GitHub: failed to parse release JSON: ") + e.what());
        }
        return "";
    }

    bool downloadFile(const std::string& url, const std::string& path, const std::string& token) {
        brls::Logger::debug("Downloading file: {}, in the location : {}", url, path);
        utils::debugLog(fmt::format("downloadFile: url={} path={} token={}", url, path, token.empty() ? "no" : "yes"));

        // --- Step 1: Check if it's a Google Drive URL ---
        std::string finalUrl = url;
        bool githubAsset = false;

        if (!token.empty()) {
            std::string assetUrl = resolveGithubReleaseAsset(url, token);
            if (!assetUrl.empty()) {
                finalUrl = assetUrl;
                githubAsset = true;
            }
        }

        if (url.find("drive.google.com") != std::string::npos ||
            url.find("drive.usercontent.google.com") != std::string::npos) {
            finalUrl = resolveGoogleDriveUrl(url);
            if (finalUrl.empty()) {
                brls::Logger::error("Failed to resolve Google Drive URL");
                return false;
            }
            brls::Logger::debug("Resolved Google Drive URL: {}", finalUrl);
        }

        // --- Step 2: Download the actual file ---
        auto curl = curl_easy_init();
        if (!curl) {
            brls::Logger::error("Failed to initialize curl");
            return false;
        }

        curl_easy_setopt(curl, CURLOPT_URL, finalUrl.c_str());
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, downloadFileProgress);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);

        // Set cookies (required by Google Drive for large files)
        curl_easy_setopt(curl, CURLOPT_COOKIEFILE, "");

        struct curl_slist* headers = nullptr;
        if (!token.empty()) {
            std::string authHeader = "Authorization: token " + token;
            headers = curl_slist_append(headers, authHeader.c_str());
            if (githubAsset)
                headers = curl_slist_append(headers, "Accept: application/octet-stream");
        }
        headers = curl_slist_append(headers, "User-Agent: UAModDownloader");
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);

        // Large receive buffer — reduces callback frequency from ~40k calls to ~600 for a 630MB file
        curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 524288L); // 512 KB

        // Try HTTP/2 for better throughput; falls back to HTTP/1.1 if unsupported
        curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_2TLS);

        FILE* fp = fopen(path.c_str(), "wb");
        if (!fp) {
            brls::Logger::error("downloadFile: failed to open {}", path);
            if (headers) curl_slist_free_all(headers);
            curl_easy_cleanup(curl);
            return false;
        }
        // 1 MB kernel write buffer — writer thread flushes large sequential chunks
        std::vector<char> fileBuf(1024 * 1024);
        setvbuf(fp, fileBuf.data(), _IOFBF, fileBuf.size());

        AsyncWriter writer(fp);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallbackFile);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &writer);

        auto res = curl_easy_perform(curl);
        writer.finish(); // flush remaining chunks and join writer thread
        fclose(fp);
        long httpCode = 0;
        curl_off_t downloaded = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
        curl_easy_getinfo(curl, CURLINFO_SIZE_DOWNLOAD_T, &downloaded);
        if (headers) curl_slist_free_all(headers);
        curl_easy_cleanup(curl);

        utils::debugLog(fmt::format("downloadFile: curl={} http={} bytes={}", curl_easy_strerror(res), httpCode, (long long)downloaded));

        if (res != CURLE_OK) {
            brls::Logger::error("downloadFile: curl error: {}", curl_easy_strerror(res));
            std::filesystem::remove(path);
            return false;
        }
        if (httpCode >= 400) {
            // The body would be an error page, not the archive
            utils::debugLog(fmt::format("downloadFile: HTTP {} - download rejected (private repo without a valid token?)", httpCode));
            std::filesystem::remove(path);
            return false;
        }
        return true;
    }

} // namespace net
