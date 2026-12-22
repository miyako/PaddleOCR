#include "paddle_ocr/model_registry.h"

#include "paddle_ocr/platform.h"

#include <algorithm>

namespace fs = std::filesystem;

namespace paddle_ocr {
namespace {

[[noreturn]] void invalid(const std::string& message) {
    throw Error("model_missing", "Invalid model manifest: " + message, {{"field", "models.json"}});
}

const Json& field(const Json& object, const char* name, Json::value_t type) {
    if (!object.is_object() || !object.contains(name)) invalid(std::string("missing ") + name);
    const Json& value = object.at(name);
    const bool matches = value.type() == type ||
                         (type == Json::value_t::number_unsigned && value.is_number_unsigned());
    if (!matches) invalid(std::string("wrong type for ") + name);
    return value;
}

std::string text(const Json& object, const char* name) {
    return field(object, name, Json::value_t::string).get<std::string>();
}

std::vector<ModelFile> files(const Json& object, const fs::path& root) {
    std::vector<ModelFile> result;
    for (const auto& item : field(object, "files", Json::value_t::array)) {
        ModelFile file{text(item, "path"),
                       field(item, "size", Json::value_t::number_unsigned).get<std::uintmax_t>(),
                       text(item, "sha256")};
        if (file.sha256.size() != 64 || file.sha256.find_first_not_of("0123456789abcdef") != std::string::npos) {
            invalid("sha256 must be 64 lowercase hexadecimal digits");
        }
        contained_path(root, file.path);
        result.push_back(std::move(file));
    }
    if (result.empty()) invalid("files must not be empty");
    return result;
}

}  // namespace

fs::path contained_path(const fs::path& root, const std::string& relative) {
    const auto reject = [&]() {
        throw Error("model_missing", "Model path escapes the model folder", {{"path", relative}});
    };
    if (relative.empty() || relative.front() == '/' || relative.find('\\') != std::string::npos ||
        relative.find(':') != std::string::npos || relative.find('\0') != std::string::npos) {
        reject();
    }
    const fs::path path = to_path(relative);
    for (const auto& part : path) {
        if (part == ".." || part == "." || part.empty()) reject();
    }
    // weakly_canonical resolves symlinks in whatever prefix exists.
    std::error_code error;
    const fs::path base = fs::weakly_canonical(root, error);
    const fs::path full = fs::weakly_canonical(root / path, error);
    if (error || std::mismatch(base.begin(), base.end(), full.begin(), full.end()).first != base.end()) reject();
    return root / path;
}

fs::path ModelRegistry::find_root(const std::string& override_root) {
    std::error_code error;
    if (!override_root.empty()) {
        const fs::path root = fs::absolute(to_path(override_root), error);
        if (error || !fs::is_regular_file(root / "models.json", error)) {
            throw Error("model_missing", "The model folder has no models.json", {{"field", "models.json"}});
        }
        return root;
    }
    // Resources/bin/<platform>/paddle-ocr uses ../../models; a loose CLI uses ./models.
    const fs::path directory = executable_path().parent_path();
    for (const char* candidate : {"models", "../models", "../../models"}) {
        const fs::path root = (directory / candidate).lexically_normal();
        if (fs::is_regular_file(root / "models.json", error)) return root;
    }
    throw Error("model_missing", "No model folder was found beside the executable", {{"field", "models.json"}});
}

ModelRegistry ModelRegistry::open(const std::string& override_root) {
    ModelRegistry registry;
    registry.root_ = find_root(override_root);
    const Json manifest = Json::parse(read_file(registry.root_ / "models.json", 1 << 20), nullptr, false);
    if (manifest.is_discarded() || !manifest.is_object()) invalid("not a JSON object");
    if (field(manifest, "schema", Json::value_t::number_unsigned) != 1) invalid("unsupported schema");
    for (const auto& item : field(manifest, "models", Json::value_t::array)) {
        ModelTier tier;
        tier.tier = text(item, "tier");
        if (tier.tier != "tiny" && tier.tier != "small" && tier.tier != "medium") invalid("unknown tier");
        for (const auto& other : registry.tiers_) {
            if (other.tier == tier.tier) invalid("duplicate tier");
        }
        tier.detector = contained_path(registry.root_, text(item, "detector"));
        tier.recognizer = contained_path(registry.root_, text(item, "recognizer"));
        tier.languages = field(item, "languages", Json::value_t::array);
        tier.japanese = std::find(tier.languages.begin(), tier.languages.end(), "ja") != tier.languages.end();
        tier.files = files(item, registry.root_);
        registry.tiers_.push_back(std::move(tier));
    }
    const Json& item = field(manifest, "orientation", Json::value_t::object);
    registry.orientation_ = {contained_path(registry.root_, text(item, "path")), files(item, registry.root_)};
    return registry;
}

void ModelRegistry::check_files(const std::vector<ModelFile>& files, bool hash) const {
    for (const auto& file : files) {
        const fs::path path = contained_path(root_, file.path);
        std::error_code error;
        if (!fs::is_regular_file(path, error)) {
            throw Error("model_missing", "A model file is missing", {{"path", file.path}});
        }
        if (fs::file_size(path, error) != file.size || (hash && sha256_file(path) != file.sha256)) {
            throw Error("model_integrity_failed", "A model file does not match its manifest", {{"path", file.path}});
        }
    }
}

const ModelTier& ModelRegistry::require(const std::string& name) const {
    for (const auto& tier : tiers_) {
        if (tier.tier != name) continue;
        check_files(tier.files, false);
        check_files(orientation_.files, false);
        return tier;
    }
    throw Error("model_missing", "The " + name + " model is not bundled", {{"model", name}});
}

Json ModelRegistry::verify(const std::string& name) const {
    Json models = Json::array();
    for (const auto& tier : tiers_) {
        if (!name.empty() && tier.tier != name) continue;
        check_files(tier.files, true);
        std::uintmax_t bytes = 0;
        for (const auto& file : tier.files) bytes += file.size;
        models.push_back({{"tier", tier.tier}, {"files", tier.files.size()}, {"bytes", bytes}});
    }
    if (models.empty()) {
        throw Error("model_missing", name.empty() ? "No model is bundled" : "The " + name + " model is not bundled",
                    {{"model", name}});
    }
    check_files(orientation_.files, true);
    return {{"models", models}, {"orientation", true}};
}

}  // namespace paddle_ocr
