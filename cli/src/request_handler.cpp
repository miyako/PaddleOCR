#include "paddle_ocr/request_handler.h"

#include "paddle_ocr/platform.h"
#include "paddle_ocr/reading_order.h"

#include <chrono>
#include <cmath>
#include <set>

namespace paddle_ocr {
namespace {

// Four decimals are well below model noise and keep output stable to compare.
Json confidence(const std::optional<float>& value) {
    if (!value) return nullptr;
    return std::round(double(*value) * 1e4) / 1e4;
}

[[noreturn]] void invalid(const std::string& message, const std::string& field) {
    throw Error("invalid_request", message, {{"field", field}});
}

void require_known(const Json& object, const std::set<std::string>& names) {
    for (const auto& item : object.items()) {
        if (!names.count(item.key())) invalid("Unknown field: " + item.key(), item.key());
    }
}

void require_protocol(const Json& object) {
    if (!object.contains("protocol")) invalid("protocol is required", "protocol");
    const Json& value = object.at("protocol");
    if (!value.is_number_integer() || value != protocol_version) invalid("protocol must be 1", "protocol");
}

std::optional<Json> find_id(const Json& object) {
    if (!object.contains("id")) return std::nullopt;
    const Json& id = object.at("id");
    if (id.is_number_integer() || (id.is_string() && id.get_ref<const std::string&>().size() <= 256)) return id;
    return std::nullopt;
}

}  // namespace

std::string dump(const Json& value) { return value.dump(-1, ' ', false, Json::error_handler_t::replace); }

Json error_object(const Error& error) {
    Json value = {{"code", error.code()}, {"message", error.what()}, {"details", Json::object()}};
    for (const auto& [name, detail] : error.details()) value["details"][name] = detail;
    return value;
}

Json result_object(const OcrResult& result, Task task) {
    Json value = {{"width", result.width}, {"height", result.height}};
    if (task != Task::detect) value["text"] = result.text;
    value["lines"] = Json::array();
    for (const auto& line : result.lines) {
        Json item = Json::object();
        if (task != Task::detect) {
            item["text"] = line.text;
            item["score"] = confidence(line.score);
        }
        item["detScore"] = confidence(line.det_score);
        if (task != Task::detect) item["angle"] = line.angle ? Json(*line.angle) : Json(nullptr);
        item["box"] = Json::array();
        for (const Point p : line.box) item["box"].push_back({std::lround(p.x), std::lround(p.y)});
        value["lines"].push_back(std::move(item));
    }
    value["elapsedMs"] = result.elapsed_ms;
    return value;
}

Json success_response(const std::optional<Json>& id, Json value) {
    Json response = {{"protocol", protocol_version}};
    if (id) response["id"] = *id;
    response["ok"] = true;
    response["value"] = std::move(value);
    return response;
}

Json error_response(const std::optional<Json>& id, const Error& error) {
    Json response = {{"protocol", protocol_version}};
    if (id) response["id"] = *id;
    response["ok"] = false;
    response["error"] = error_object(error);
    return response;
}

const char* task_name(Task task) {
    return task == Task::ocr ? "ocr" : task == Task::detect ? "detect" : "recognize";
}

std::optional<Task> parse_task(const std::string& name) {
    for (const Task task : {Task::ocr, Task::detect, Task::recognize}) {
        if (name == task_name(task)) return task;
    }
    return std::nullopt;
}

bool looks_like_url(const std::string& path) {
    const auto end = path.find("://");
    // A one-letter scheme would be a Windows drive.
    return end != std::string::npos && end > 1 &&
           path.substr(0, end).find_first_not_of(
               "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+-.") == std::string::npos;
}

std::string decode_base64(const std::string& text) {
    const auto digit = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        return c == '+' ? 62 : c == '/' ? 63 : -1;
    };
    std::size_t length = text.size();
    if (length == 0 || length % 4) invalid("input.base64 is not valid base64", "input.base64");
    while (length && text.size() - length < 2 && text[length - 1] == '=') --length;
    std::string bytes;
    bytes.reserve(length * 3 / 4);
    std::uint32_t buffer = 0;
    int bits = 0;
    for (std::size_t i = 0; i < length; ++i) {
        const int value = digit(text[i]);
        if (value < 0) invalid("input.base64 is not valid base64", "input.base64");
        buffer = (buffer << 6 | std::uint32_t(value)) & 0xffffff;
        bits += 6;
        if (bits >= 8) bits -= 8, bytes += char(buffer >> bits & 0xff);
    }
    if (buffer & ((1u << bits) - 1)) invalid("input.base64 is not valid base64", "input.base64");
    return bytes;
}

Json capabilities(const ModelRegistry* registry) {
    Json value = Json::object();
    value["target"] = target_name();
    value["supported"] = inference_available();
    value["engine"] = engine_description();
    value["models"] = Json::array();
    if (registry) {
        for (const auto& tier : registry->tiers()) {
            value["models"].push_back({{"tier", tier.tier},
                                       {"default", tier.tier == "small"},
                                       {"japanese", tier.japanese},
                                       {"languages", tier.languages}});
        }
    }
    value["methods"] = {"ocr", "detect", "recognize"};
    value["formats"] = {"png", "jpeg", "bmp", "tiff", "webp"};
    value["limits"] = {{"inputBytes", Limits::max_input_bytes},
                       {"pixels", Limits::max_pixels},
                       {"frameBytes", Limits::max_frame_bytes}};
    value["options"] = describe_options();
    return value;
}

Json parse_object(const std::string& text) {
    if (!valid_utf8(text)) throw Error("invalid_request", "Request is not valid UTF-8");
    // JSON leaves duplicate names undefined; accepting one of two paths or
    // options at random would be worse than refusing. The depth limit also
    // stops hostile nesting.
    std::vector<std::set<std::string>> scopes;
    bool duplicate = false;
    const Json::parser_callback_t callback = [&](int depth, Json::parse_event_t event, Json& parsed) {
        if (depth > 16) throw Error("invalid_request", "Request is nested too deeply");
        if (event == Json::parse_event_t::object_start) scopes.emplace_back();
        if (event == Json::parse_event_t::object_end) scopes.pop_back();
        if (event == Json::parse_event_t::key && !scopes.back().insert(parsed.get<std::string>()).second) duplicate = true;
        return true;
    };
    Json object = Json::parse(text, callback, false);
    if (object.is_discarded()) throw Error("invalid_request", "Request is not valid JSON");
    if (!object.is_object()) throw Error("invalid_request", "Request must be a JSON object");
    if (duplicate) throw Error("invalid_request", "Request repeats a field name");
    return object;
}

OcrRequest parse_ocr_request(const Json& object, const OcrOptions& defaults) {
    require_protocol(object);
    require_known(object, {"protocol", "id", "method", "input", "options", "output"});
    OcrRequest request;
    request.id = find_id(object);
    request.options = defaults;
    if (!object.contains("method") || !object.at("method").is_string()) invalid("method is required", "method");
    const auto task = parse_task(object.at("method").get<std::string>());
    if (!task) invalid("Unknown method", "method");
    request.task = *task;
    if (object.contains("output") && object.at("output") != "json") invalid("output must be \"json\"", "output");
    if (!object.contains("input") || !object.at("input").is_object()) invalid("input must be an object", "input");
    const Json& input = object.at("input");
    for (const auto& item : input.items()) {
        if (item.key() != "path" && item.key() != "base64") {
            invalid("Unknown field: input." + item.key(), "input." + item.key());
        }
        if (!item.value().is_string()) invalid("input." + item.key() + " must be a string", "input." + item.key());
    }
    if (input.size() != 1) invalid("Exactly one of input.path or input.base64 is required", "input");
    if (input.contains("path")) {
        const std::string path = input.at("path").get<std::string>();
        if (looks_like_url(path)) invalid("URLs are not supported", "input.path");
        if (path.find('\0') != std::string::npos || !to_path(path).is_absolute()) {
            invalid("input.path must be an absolute path", "input.path");
        }
        request.path = path;
    } else {
        request.bytes = decode_base64(input.at("base64").get_ref<const std::string&>());
    }
    if (object.contains("options")) apply_json_options(request.options, object.at("options"), request.task);
    return request;
}

OcrResult execute(OcrEngine& engine, const OcrRequest& request) {
    const auto start = std::chrono::steady_clock::now();
    const Image image = decode_image(request.path ? read_file(to_path(*request.path), Limits::max_input_bytes)
                                                  : request.bytes);
    OcrResult result = engine.run(image, request.task, request.options);
    assemble(result);
    result.elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    log(LogLevel::info, std::string(task_name(request.task)) + ": " + std::to_string(result.lines.size()) +
                            " lines, " + std::to_string(result.elapsed_ms) + " ms");
    return result;
}

std::string RequestHandler::handle(const std::string& frame) {
    std::optional<Json> id = Json(nullptr);
    try {
        const Json object = parse_object(frame);
        const auto found = find_id(object);
        if (!found) invalid("id must be an integer or a string of at most 256 bytes", "id");
        id = found;
        const std::string method =
            object.contains("method") && object.at("method").is_string() ? object.at("method").get<std::string>() : "";
        if (method == "ping" || method == "shutdown") {
            require_protocol(object);
            require_known(object, {"protocol", "id", "method"});
            if (method == "ping") return dump(success_response(id, {{"status", "ready"}, {"requests", completed_}}));
            stopping_ = true;
            return dump(success_response(id, {{"status", "shutting_down"}}));
        }
        const OcrRequest request = parse_ocr_request(object, defaults_);
        Json value = result_object(execute(engine_, request), request.task);
        ++completed_;
        return dump(success_response(id, std::move(value)));
    } catch (const Error& error) {
        return dump(error_response(id, error));
    } catch (const std::bad_alloc&) {
        return dump(error_response(id, Error("inference_failed", "Not enough memory to process the request")));
    } catch (const std::exception& error) {
        log(LogLevel::debug, error.what());
        return dump(error_response(id, Error("inference_failed", "The request failed")));
    }
}

int serve_stdio(RequestHandler& handler, const Json& ready) {
    write_stdout(dump(ready) + "\n");
    std::string buffer;
    std::vector<char> chunk(1 << 16);
    std::size_t scanned = 0;
    while (!handler.stopping()) {
        const std::size_t newline = buffer.find('\n', scanned);
        if (newline != std::string::npos) {
            const std::string frame = buffer.substr(0, newline);
            buffer.erase(0, newline + 1);
            if (buffer.capacity() > (1u << 20) && buffer.size() < (1u << 16)) buffer.shrink_to_fit();
            scanned = 0;
            write_stdout(handler.handle(frame) + "\n");
            continue;
        }
        scanned = buffer.size();
        if (buffer.size() > Limits::max_frame_bytes) {
            // The stream can no longer be framed reliably: answer once and stop.
            const Error error("invalid_request", "Frame exceeds the size limit",
                              {{"maximumBytes", std::to_string(Limits::max_frame_bytes)}});
            write_stdout(dump(error_response(Json(nullptr), error)) + "\n");
            return 1;
        }
        const std::size_t count = read_some(chunk.data(), chunk.size());
        if (count == 0) {
            // EOF is a graceful shutdown, but half a request deserves an answer.
            if (!buffer.empty()) write_stdout(handler.handle(buffer) + "\n");
            return 0;
        }
        buffer.append(chunk.data(), count);
    }
    return 0;
}

}  // namespace paddle_ocr
