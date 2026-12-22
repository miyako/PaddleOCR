// The single table of OCR options: CLI flags, JSON names, ranges and defaults.
#pragma once

#include "paddle_ocr/types.h"

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

namespace paddle_ocr {

using Json = nlohmann::ordered_json;

struct NumericOption {
    const char* flag;
    const char* name;
    bool integer;
    double minimum;
    double maximum;
    double (*get)(const OcrOptions&);
    void (*set)(OcrOptions&, double);
};

const std::vector<NumericOption>& numeric_options();

// Throws Error("invalid_options") naming the field, its range and the value.
void set_numeric(OcrOptions& options, const NumericOption& option, double value);

// Options without effect on a task are errors rather than silently ignored.
bool option_applies(const std::string& name, Task task);

// Applies a JSON "options" object; unknown fields and wrong types are rejected.
void apply_json_options(OcrOptions& options, const Json& value, Task task);

Json describe_options();

}  // namespace paddle_ocr
