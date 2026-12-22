// Protocol 1: JSON shapes and transport-independent request handling.
#pragma once

#include "paddle_ocr/engine.h"
#include "paddle_ocr/options.h"

#include <memory>
#include <optional>
#include <string>

namespace paddle_ocr {

inline constexpr int protocol_version = 1;

// Serializes to one line; invalid UTF-8 can never reach the output.
std::string dump(const Json& value);
Json error_object(const Error& error);
Json result_object(const OcrResult& result, Task task);

// `id` is absent for one-shot output and null when a request had none.
Json success_response(const std::optional<Json>& id, Json value);
Json error_response(const std::optional<Json>& id, const Error& error);

const char* task_name(Task task);
std::optional<Task> parse_task(const std::string& name);
std::string decode_base64(const std::string& text);
bool looks_like_url(const std::string& path);

// Full capability report, shared by --capabilities and the ready event.
Json capabilities(const ModelRegistry* registry);

struct OcrRequest {
    std::optional<Json> id;
    Task task = Task::ocr;
    std::optional<std::string> path;
    std::string bytes;
    OcrOptions options;
};

// Parses a text that must be one JSON object without duplicate names.
Json parse_object(const std::string& text);
// Validates everything after the id; `defaults` come from the command line.
OcrRequest parse_ocr_request(const Json& object, const OcrOptions& defaults);

OcrResult execute(OcrEngine& engine, const OcrRequest& request);

// Handles one server frame at a time and never throws for request errors.
class RequestHandler {
public:
    RequestHandler(OcrEngine& engine, OcrOptions defaults) : engine_(engine), defaults_(defaults) {}
    std::string handle(const std::string& frame);
    bool stopping() const { return stopping_; }

private:
    OcrEngine& engine_;
    OcrOptions defaults_;
    std::uint64_t completed_ = 0;
    bool stopping_ = false;
};

// Reads frames from stdin until shutdown or EOF; returns the exit code.
int serve_stdio(RequestHandler& handler, const Json& ready);

}  // namespace paddle_ocr
