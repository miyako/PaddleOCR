#include "paddle_ocr/commands.h"

#include "paddle_ocr/model_registry.h"
#include "paddle_ocr/request_handler.h"

#include <algorithm>

namespace fs = std::filesystem;

namespace paddle_ocr {
namespace {

constexpr int exit_partial = 10;

void require_inference() {
    if (inference_available()) return;
    throw Error("unsupported_target", "OCR inference is not available for this platform", {{"target", target_name()}});
}

struct Session {
    ModelRegistry registry;
    std::unique_ptr<OcrEngine> engine;
};

Session open_session(const Arguments& arguments) {
    require_inference();
    Session session{ModelRegistry::open(arguments.model_dir), nullptr};
    session.engine =
        make_engine(session.registry.require(arguments.model), session.registry.orientation(), arguments.threads);
    return session;
}

void deliver(const Arguments& arguments, const std::string& bytes) {
    if (arguments.output) {
        write_file(to_path(*arguments.output), bytes);
    } else {
        write_stdout(bytes);
    }
}

std::string render(const OcrResult& result, Task task, Format format, const std::optional<Json>& id) {
    if (format == Format::text) return result.text.empty() ? "" : result.text + "\n";
    return dump(success_response(id, result_object(result, task))) + "\n";
}

int run_single(const Arguments& arguments) {
    OcrRequest request;
    if (arguments.request) {
        const Json object = parse_object(read_file(to_path(*arguments.request), Limits::max_frame_bytes));
        request = parse_ocr_request(object, arguments.options);
        if (arguments.format == Format::text && request.task == Task::detect) {
            throw Error("invalid_arguments", "detect has no text output; use --to json", {{"argument", "--to"}});
        }
    } else {
        for (const auto& [used, flag] : {std::pair{arguments.recursive, "--recursive"},
                                         std::pair{arguments.output_dir.has_value(), "--output-dir"},
                                         std::pair{arguments.fail_fast, "--fail-fast"}}) {
            if (used) {
                throw Error("invalid_arguments", std::string(flag) + " requires a directory input", {{"argument", flag}});
            }
        }
        request.task = arguments.task;
        request.options = arguments.options;
        require_inference();
        if (*arguments.input == "-") {
            request.bytes = read_stdin(Limits::max_input_bytes);
        } else {
            request.path = *arguments.input;
        }
    }
    const Session session = open_session(arguments);
    const OcrResult result = execute(*session.engine, request);
    const Format fallback = request.task == Task::detect ? Format::json : Format::text;
    deliver(arguments, render(result, request.task, arguments.format.value_or(fallback), request.id));
    return 0;
}

bool image_name(const fs::path& path) {
    std::string extension = to_utf8(path.extension());
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return c < 128 ? char(std::tolower(c)) : char(c); });
    static const char* const known[] = {".png", ".jpg", ".jpeg", ".bmp", ".tif", ".tiff", ".webp"};
    return std::find(std::begin(known), std::end(known), extension) != std::end(known);
}

// Relative '/'-separated names in byte order, so batches repeat exactly.
std::vector<std::string> list_images(const fs::path& root, bool recursive) {
    std::vector<std::string> names;
    const auto visit = [&](const fs::directory_entry& entry) {
        std::error_code error;
        if (entry.is_regular_file(error) && image_name(entry.path())) {
            const auto name = entry.path().lexically_relative(root).generic_u8string();
            names.emplace_back(name.begin(), name.end());
        }
    };
    try {
        if (recursive) {
            for (const auto& entry : fs::recursive_directory_iterator(root)) visit(entry);
        } else {
            for (const auto& entry : fs::directory_iterator(root)) visit(entry);
        }
    } catch (const fs::filesystem_error&) {
        throw Error("io_failed", "Cannot list the input directory", {{"field", "input"}});
    }
    std::sort(names.begin(), names.end());
    return names;
}

int run_directory(const Arguments& arguments) {
    const Format format = arguments.format.value_or(Format::jsonl);
    if (format == Format::text && !arguments.output_dir) {
        throw Error("invalid_arguments", "--to text for a directory requires --output-dir", {{"argument", "--to"}});
    }
    const fs::path root = to_path(*arguments.input);
    const auto names = list_images(root, arguments.recursive);
    const Session session = open_session(arguments);
    const std::string suffix = format == Format::text ? ".txt" : ".json";

    Json results = Json::array();
    std::string lines;
    std::size_t failed = 0, processed = 0;
    for (const auto& name : names) {
        Json record = {{"protocol", protocol_version}, {"ok", true}, {"path", name}};
        ++processed;
        try {
            fs::path destination;
            if (arguments.output_dir) {
                // The full input name is kept, so a.png and a.jpg never collide.
                destination = to_path(*arguments.output_dir) / to_path(name + suffix);
                std::error_code error;
                if (!arguments.overwrite && fs::exists(destination, error)) {
                    throw Error("io_failed", "The output file already exists", {{"field", "output"}});
                }
            }
            OcrRequest request;
            request.task = arguments.task;
            request.options = arguments.options;
            request.path = to_utf8(root / to_path(name));
            const OcrResult result = execute(*session.engine, request);
            if (arguments.output_dir) {
                std::error_code error;
                fs::create_directories(destination.parent_path(), error);
                write_file(destination, render(result, arguments.task, format == Format::text ? format : Format::json, {}));
                record["output"] = name + suffix;
            } else {
                record["value"] = result_object(result, arguments.task);
            }
        } catch (const Error& error) {
            ++failed;
            record["ok"] = false;
            record["error"] = error_object(error);
        }
        const bool stop = arguments.fail_fast && !record["ok"].get<bool>();
        if (format == Format::json) {
            results.push_back(std::move(record));
        } else if (arguments.output) {
            lines += dump(record) + "\n";
        } else {
            write_stdout(dump(record) + "\n");
        }
        if (stop) break;
    }
    if (format == Format::json) {
        lines = dump({{"protocol", protocol_version},
                      {"ok", failed == 0},
                      {"total", names.size()},
                      {"processed", processed},
                      {"failed", failed},
                      {"results", std::move(results)}}) + "\n";
    }
    if (!lines.empty() || arguments.output) deliver(arguments, lines);
    if (failed == 0) return 0;
    return failed == processed ? 1 : exit_partial;
}

int run_capabilities(const Arguments& arguments, const std::string& version) {
    std::optional<ModelRegistry> registry;
    try {
        registry = ModelRegistry::open(arguments.model_dir);
    } catch (const Error&) {
        // A bare executable can still describe itself; asking to verify, or
        // naming a folder, makes the missing models an error.
        if (arguments.verify || !arguments.model_dir.empty()) throw;
    }
    Json value = {{"version", version}};
    value.update(capabilities(registry ? &*registry : nullptr));
    if (arguments.verify) value["verified"] = registry->verify("");
    write_stdout(dump(success_response({}, std::move(value))) + "\n");
    return 0;
}

int run_server(const Arguments& arguments) {
    const Session session = open_session(arguments);
    session.engine->load(Task::ocr, true);
    RequestHandler handler(*session.engine, arguments.options);
    return serve_stdio(handler, {{"protocol", protocol_version},
                                 {"event", "ready"},
                                 {"model", arguments.model},
                                 {"capabilities", capabilities(&session.registry)}});
}

}  // namespace

int run(const Arguments& arguments, const std::string& version) {
    set_log_level(arguments.log_level);
    std::error_code error;
    switch (arguments.command) {
        case Command::help:
            write_stdout(usage);
            return 0;
        case Command::version:
            write_stdout(dump({{"protocol", protocol_version}, {"version", version}}) + "\n");
            return 0;
        case Command::capabilities:
            return run_capabilities(arguments, version);
        case Command::verify:
            write_stdout(dump(success_response({}, ModelRegistry::open(arguments.model_dir)
                                                       .verify(arguments.model_given ? arguments.model : ""))) + "\n");
            return 0;
        case Command::serve:
            return run_server(arguments);
        case Command::run:
            if (arguments.input && *arguments.input != "-" && fs::is_directory(to_path(*arguments.input), error)) {
                return run_directory(arguments);
            }
            return run_single(arguments);
    }
    return 1;
}

int exit_code(const Error& error) {
    if (error.code() == "unsupported_target") return 3;
    if (error.code() == "invalid_arguments" || error.code() == "invalid_options" || error.code() == "invalid_request") {
        return 2;
    }
    return 1;
}

}  // namespace paddle_ocr
