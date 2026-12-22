// Command-line grammar. Parsing is pure: no file or model is touched.
#pragma once

#include "paddle_ocr/platform.h"
#include "paddle_ocr/types.h"

#include <optional>
#include <string>
#include <vector>

namespace paddle_ocr {

enum class Command { help, version, capabilities, verify, serve, run };
enum class Format { text, json, jsonl };

struct Arguments {
    Command command = Command::run;
    Task task = Task::ocr;
    std::string model = "small";
    bool model_given = false;
    std::string model_dir;
    int threads = 0;
    OcrOptions options;
    std::optional<std::string> input;    // "-" is stdin
    std::optional<std::string> request;  // absolute path of a JSON request
    std::optional<Format> format;
    std::optional<std::string> output;
    std::optional<std::string> output_dir;
    bool recursive = false;
    bool overwrite = false;
    bool fail_fast = false;
    bool verify = false;
    LogLevel log_level = LogLevel::error;
};

// Throws invalid_arguments or invalid_options; both exit with status 2.
Arguments parse_arguments(const std::vector<std::string>& arguments);
extern const char* const usage;

}  // namespace paddle_ocr
