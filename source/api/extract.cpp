#include "api/extract.hpp"
#include "utils/progress_event.hpp"
#include "utils/utils.hpp"
#include <fmt/format.h>
#include <archive.h>
#include <archive_entry.h>
#include <filesystem>
#include <cstdio>
#include <ctime>
#include <vector>
#include <cctype>
#include <switch.h>
#include <borealis.hpp>
#include <unistd.h>

namespace fs = std::filesystem;

namespace extract {

    // Допоміжна функція для повного видалення
    void forceDelete(const std::string& path) {
        std::error_code ec;
        if (!fs::exists(path)) return;
        
        fs::remove_all(path, ec);
        if (fs::exists(path)) {
            // Якщо не видалилося, пробуємо rmdir (тільки для порожніх папок)
            rmdir(path.c_str());
        }
    }

    // True if one of the folders in the relative path (not the file name) is called dirName
    static bool isInside(const fs::path& relative, const std::string& dirName) {
        for (const auto& part : relative.parent_path()) {
            if (part == dirName) return true;
        }
        return false;
    }

    static std::string toUpper(std::string s) {
        for (auto& c : s) c = std::toupper(static_cast<unsigned char>(c));
        return s;
    }

    static bool isTitleId(const std::string& s) {
        if (s.size() != 16) return false;
        for (unsigned char c : s) if (!std::isxdigit(c)) return false;
        return true;
    }

    struct ModRoot {
        fs::path path;
        std::string tid; // destination title ID under contents/
    };

    // Folders holding romfs/exefs. Folders named like a title ID are installed under that ID
    // (an archive may carry several games). Otherwise one root is used, preferring the requested tid.
    static std::vector<ModRoot> findModRoots(const fs::path& startPath, const std::string& tid) {
        std::vector<ModRoot> roots;
        fs::path first;
        bool tidFound = false;
        for (const auto& entry : fs::recursive_directory_iterator(startPath)) {
            const std::string name = entry.path().filename().string();
            if (!entry.is_directory() || (name != "romfs" && name != "exefs")) continue;
            if (isInside(entry.path().lexically_relative(startPath), "exefs_patches")) continue;

            const fs::path root = entry.path().parent_path();
            const std::string rootName = root.filename().string();
            bool known = false;
            for (const auto& r : roots) if (r.path == root) known = true;
            if (known) continue;

            if (isTitleId(rootName)) {
                roots.push_back({root, toUpper(rootName)});
                if (toUpper(rootName) == toUpper(tid)) tidFound = true;
            } else if (first.empty() || toUpper(rootName) == toUpper(tid)) {
                first = root;
            }
        }
        if (!first.empty() && !tidFound && roots.empty()) roots.push_back({first, tid});
        return roots;
    }

    // Pairs every installable file with its destination, relative to sdmc:/atmosphere
    std::vector<std::pair<fs::path, fs::path>> planInstall(const fs::path& tempDir, const std::string& tid) {
        const auto modRoots = findModRoots(tempDir, tid);
        std::vector<std::pair<fs::path, fs::path>> plan;

        for (const auto& entry : fs::recursive_directory_iterator(tempDir)) {
            if (entry.is_directory()) continue;
            const fs::path relative = entry.path().lexically_relative(tempDir);

            // exefs_patches is shared by all games and lives outside contents/<tid>
            if (isInside(relative, "exefs_patches") && !isInside(relative, "romfs")) {
                fs::path dest;
                bool found = false;
                for (const auto& part : relative) {
                    if (part == "exefs_patches") found = true;
                    if (found) dest /= part;
                }
                plan.emplace_back(entry.path(), dest);
                continue;
            }

            bool placed = false;
            for (const auto& root : modRoots) {
                const fs::path inRoot = entry.path().lexically_relative(root.path);
                if (inRoot.empty() || inRoot.begin()->string() == "..") continue;
                if (inRoot.begin()->string() == "atmosphere") continue;
                plan.emplace_back(entry.path(), fs::path("contents") / root.tid / inRoot);
                placed = true;
                break;
            }
            if (placed) continue;

            utils::debugLog("extract: not installed: " + relative.string());
        }
        return plan;
    }

    // Merges the planned files into destRoot one by one, so files from other mods stay in place.
    // A file that would be overwritten is moved to backupRoot first.
    bool installFiles(const std::vector<std::pair<fs::path, fs::path>>& plan, const fs::path& destRoot, const fs::path& backupRoot) {
        std::error_code ec;

        bool ok = true;
        for (const auto& [src, relative] : plan) {
            const fs::path dest = destRoot / relative;
            const fs::path backup = backupRoot / relative;
            bool backedUp = false;

            fs::create_directories(dest.parent_path(), ec);

            if (fs::exists(dest, ec)) {
                fs::create_directories(backup.parent_path(), ec);
                fs::rename(dest, backup, ec);
                if (ec) {
                    utils::debugLog(fmt::format("extract: backup failed, keeping existing {}: {}", dest.string(), ec.message()));
                    ok = false;
                    continue;
                }
                backedUp = true;
                brls::Logger::info("extract: backed up {} to {}", dest.string(), backup.string());
            }

            fs::rename(src, dest, ec);
            if (ec) {
                utils::debugLog(fmt::format("extract: rename failed for {} -> {}: {}", src.string(), dest.string(), ec.message()));
                ok = false;
                if (backedUp) fs::rename(backup, dest, ec);
            }
        }
        return ok;
    }

    int getFileCount(const std::string& archivePath) {
        struct archive* a = archive_read_new();
        struct archive_entry* entry;
        int count = 0;
        archive_read_support_format_all(a);
        archive_read_support_filter_all(a);
        if (archive_read_open_filename(a, archivePath.c_str(), 10240) == ARCHIVE_OK) {
            while (archive_read_next_header(a, &entry) == ARCHIVE_OK) count++;
            archive_read_close(a);
        }
        archive_read_free(a);
        return count;
    }

    bool extractEntry(const std::string& archiveFile, const std::string& outputDir, const std::string& tid) {
        brls::Logger::info("extract: starting for TID: {}", tid);
        utils::debugLog(fmt::format("extract: starting archive={} tid={}", archiveFile, tid));

        std::string baseDir = "sdmc:/config/UAModDownloader";
        std::string tempDir = baseDir + "/temp_" + tid;
        std::string atmospherePath = "sdmc:/atmosphere";
        std::error_code ec;

        try {
            // --- CLEANUP OLD TEMP DIRS ---
            for (const auto& entry : fs::directory_iterator(baseDir, ec)) {
                std::string name = entry.path().filename().string();
                if (name.find("temp_") == 0 || name.find(".garbage_") == 0)
                    fs::remove_all(entry.path(), ec);
            }

            fs::create_directories(tempDir, ec);
            brls::Logger::info("extract: tempDir created: {}", tempDir);

            int totalFiles = getFileCount(archiveFile);
            brls::Logger::info("extract: archive contains {} entries", totalFiles);
            ProgressEvent::instance().setTotalSteps(totalFiles);

            // --- EXTRACT ---
            struct archive* a = archive_read_new();
            archive_read_support_format_all(a);
            archive_read_support_filter_all(a);

            if (archive_read_open_filename(a, archiveFile.c_str(), 10240) != ARCHIVE_OK) {
                brls::Logger::error("extract: failed to open archive: {}", archive_error_string(a));
                utils::debugLog(std::string("extract: failed to open archive: ") + archive_error_string(a));
                archive_read_free(a);
                return false;
            }

            struct archive_entry* entry;
            while (archive_read_next_header(a, &entry) == ARCHIVE_OK) {
                if (ProgressEvent::instance().getInterupt()) break;

                std::string entryName = archive_entry_pathname(entry);
                brls::Logger::debug("extract: entry: {}", entryName);
                fs::path outputPath = fs::path(tempDir) / entryName;

                if (archive_entry_filetype(entry) == AE_IFDIR) {
                    fs::create_directories(outputPath, ec);
                } else {
                    fs::create_directories(outputPath.parent_path(), ec);
                    FILE* outFile = fopen(outputPath.c_str(), "wb");
                    if (outFile) {
                        const void* buff;
                        size_t size;
                        la_int64_t offset;
                        while (!ProgressEvent::instance().getInterupt() &&
                               archive_read_data_block(a, &buff, &size, &offset) == ARCHIVE_OK)
                            fwrite(buff, 1, size, outFile);
                        fclose(outFile);
                    } else {
                        brls::Logger::error("extract: failed to open output file: {}", outputPath.string());
                    }
                }
                ProgressEvent::instance().incrementStep(1);
            }
            archive_read_close(a);
            archive_read_free(a);

            // Cancelled: the unpacked files are incomplete, so install nothing
            if (ProgressEvent::instance().getInterupt()) {
                brls::Logger::info("extract: cancelled, discarding unpacked files");
                fs::remove_all(tempDir, ec);
                fs::remove(archiveFile, ec);
                return false;
            }
            brls::Logger::info("extract: archive extraction complete");

            // --- INSTALL ---
            // Collected up front: moving files while iterating over them is unsafe
            const auto plan = planInstall(tempDir, tid);

            if (plan.empty()) {
                brls::Logger::error("extract: nothing to install");
                utils::debugLog("extract: no romfs/exefs/exefs_patches in archive, tid=" + tid);
                return false;
            }

            char stamp[32] = "";
            time_t now = time(nullptr);
            strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", localtime(&now));

            brls::Logger::info("extract: installing {} file(s) to {}", plan.size(), atmospherePath);
            if (!installFiles(plan, atmospherePath, fs::path(baseDir) / "backup" / tid / stamp))
                return false;

            // --- CLEANUP ---
            if (fs::exists(archiveFile, ec)) fs::remove(archiveFile, ec);

            if (fs::exists(tempDir, ec)) {
                std::string garbage = baseDir + "/.garbage_" + tid;
                fs::remove_all(garbage, ec);
                fs::rename(tempDir, garbage, ec);
                forceDelete(garbage);
            }

            brls::Logger::info("extract: done");
            ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
            return true;

        } catch (const std::exception& e) {
            brls::Logger::error("extract: exception: {}", e.what());
            utils::debugLog(std::string("extract: exception: ") + e.what());
            return false;
        } catch (...) {
            brls::Logger::error("extract: unknown exception");
            return false;
        }
    }
}