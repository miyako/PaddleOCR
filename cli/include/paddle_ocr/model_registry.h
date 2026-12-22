// Versioned model manifest (models.json): resolution, containment, integrity.
#pragma once

#include "paddle_ocr/options.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace paddle_ocr {

struct ModelFile {
    std::string path;  // relative, '/'-separated, inside the model root
    std::uintmax_t size = 0;
    std::string sha256;
};

struct ModelTier {
    std::string tier;
    std::filesystem::path detector;
    std::filesystem::path recognizer;
    Json languages;
    bool japanese = false;
    std::vector<ModelFile> files;
};

struct OrientationModel {
    std::filesystem::path directory;
    std::vector<ModelFile> files;
};

class ModelRegistry {
public:
    // An empty override searches the locations a packaged executable uses.
    static ModelRegistry open(const std::string& override_root);
    static std::filesystem::path find_root(const std::string& override_root);

    const std::filesystem::path& root() const { return root_; }
    const std::vector<ModelTier>& tiers() const { return tiers_; }
    const OrientationModel& orientation() const { return orientation_; }

    // Cheap startup check: every file exists with its recorded size.
    const ModelTier& require(const std::string& tier) const;
    // Full SHA-256 verification. Throws model_missing or model_integrity_failed.
    Json verify(const std::string& tier_or_empty) const;

private:
    void check_files(const std::vector<ModelFile>& files, bool hash) const;

    std::filesystem::path root_;
    std::vector<ModelTier> tiers_;
    OrientationModel orientation_;
};

std::string sha256_hex(std::string_view bytes);
std::string sha256_file(const std::filesystem::path& path);

// Rejects absolute, parent-relative, drive, backslash and symlink-escaping paths.
std::filesystem::path contained_path(const std::filesystem::path& root, const std::string& relative);

}  // namespace paddle_ocr
