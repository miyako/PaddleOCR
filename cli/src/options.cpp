#include "paddle_ocr/options.h"

#include <cmath>

namespace paddle_ocr {

const std::vector<NumericOption>& numeric_options() {
    static const std::vector<NumericOption> table = {
        {"--det-limit-side", "detLimitSide", true, 64, 4000,
         [](const OcrOptions& o) { return double(o.det_limit_side); },
         [](OcrOptions& o, double v) { o.det_limit_side = int(v); }},
        {"--det-thresh", "detThresh", false, 0, 1,
         [](const OcrOptions& o) { return double(o.det_thresh); },
         [](OcrOptions& o, double v) { o.det_thresh = float(v); }},
        {"--det-box-thresh", "detBoxThresh", false, 0, 1,
         [](const OcrOptions& o) { return double(o.det_box_thresh); },
         [](OcrOptions& o, double v) { o.det_box_thresh = float(v); }},
        {"--det-unclip-ratio", "detUnclipRatio", false, 0.5, 5,
         [](const OcrOptions& o) { return double(o.det_unclip_ratio); },
         [](OcrOptions& o, double v) { o.det_unclip_ratio = float(v); }},
        {"--rec-score-thresh", "recScoreThresh", false, 0, 1,
         [](const OcrOptions& o) { return double(o.rec_score_thresh); },
         [](OcrOptions& o, double v) { o.rec_score_thresh = float(v); }},
        {"--rec-batch-size", "recBatchSize", true, 1, 64,
         [](const OcrOptions& o) { return double(o.rec_batch_size); },
         [](OcrOptions& o, double v) { o.rec_batch_size = int(v); }},
    };
    return table;
}

namespace {
// 0.3f widened to double prints as 0.30000001192092896; report what was meant.
double tidy(double value) { return std::round(value * 1e6) / 1e6; }

Json number(const NumericOption& option, double value) {
    return option.integer ? Json(static_cast<std::int64_t>(value)) : Json(tidy(value));
}

[[noreturn]] void not_applicable(const std::string& name) {
    throw Error("invalid_options", name + " does not apply to this method", {{"field", name}});
}
}  // namespace

void set_numeric(OcrOptions& options, const NumericOption& option, double value) {
    const bool valid = std::isfinite(value) && value >= option.minimum && value <= option.maximum &&
                       (!option.integer || std::floor(value) == value);
    if (!valid) {
        const std::string low = number(option, option.minimum).dump();
        const std::string high = number(option, option.maximum).dump();
        throw Error("invalid_options",
                    std::string(option.name) + " must be " + (option.integer ? "an integer" : "a number") +
                        " from " + low + " to " + high,
                    {{"field", option.name}, {"minimum", low}, {"maximum", high}});
    }
    option.set(options, value);
}

bool option_applies(const std::string& name, Task task) {
    if (task == Task::detect) return name.compare(0, 3, "det") == 0;
    if (task == Task::recognize) return name.compare(0, 3, "det") != 0;
    return true;
}

void apply_json_options(OcrOptions& options, const Json& value, Task task) {
    if (!value.is_object()) {
        throw Error("invalid_options", "options must be a JSON object", {{"field", "options"}});
    }
    for (const auto& [name, item] : value.items()) {
        if (name == "orientation") {
            if (!option_applies(name, task)) not_applicable(name);
            if (!item.is_boolean()) {
                throw Error("invalid_options", "orientation must be a Boolean", {{"field", name}});
            }
            options.orientation = item.get<bool>();
            continue;
        }
        const NumericOption* match = nullptr;
        for (const auto& option : numeric_options()) {
            if (name == option.name) match = &option;
        }
        if (!match) {
            throw Error("invalid_options", "Unknown option: " + name, {{"field", name}});
        }
        if (!option_applies(name, task)) not_applicable(name);
        if (!item.is_number()) {
            throw Error("invalid_options", name + " must be a number", {{"field", name}});
        }
        set_numeric(options, *match, item.get<double>());
    }
}

Json describe_options() {
    const OcrOptions defaults;
    Json result = Json::object();
    result["orientation"] = {{"type", "boolean"}, {"default", defaults.orientation}};
    for (const auto& option : numeric_options()) {
        result[option.name] = {{"type", option.integer ? "integer" : "number"},
                               {"default", number(option, option.get(defaults))},
                               {"minimum", number(option, option.minimum)},
                               {"maximum", number(option, option.maximum)}};
    }
    return result;
}

}  // namespace paddle_ocr
