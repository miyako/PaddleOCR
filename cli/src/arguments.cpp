#include "paddle_ocr/arguments.h"

#include "paddle_ocr/options.h"
#include "paddle_ocr/request_handler.h"

#include <cstdlib>
#include <set>

namespace paddle_ocr {

const char* const usage =
    "Usage:\n"
    "  paddle-ocr <image|directory|-> [options]\n"
    "  paddle-ocr ocr|detect|recognize <image|directory|-> [options]\n"
    "  paddle-ocr [ocr] --request <absolute-path> [options]\n"
    "  paddle-ocr serve [--protocol stdio] [options]\n"
    "  paddle-ocr verify [--model <tier>] [--model-dir <path>]\n"
    "  paddle-ocr --capabilities [--verify] [--model-dir <path>]\n"
    "  paddle-ocr --version\n"
    "\n"
    "Model:       --model tiny|small|medium  --model-dir <path>  --threads <0-64>\n"
    "Detection:   --det-limit-side <n>  --det-thresh <x>  --det-box-thresh <x>\n"
    "             --det-unclip-ratio <x>\n"
    "Recognition: --rec-score-thresh <x>  --rec-batch-size <n>\n"
    "             --orientation | --no-orientation\n"
    "Output:      --to text|json|jsonl  -o, --output <file>\n"
    "Directory:   --recursive  --output-dir <path>  --overwrite  --fail-fast\n"
    "Diagnostics: --log-level error|warn|info|debug\n"
    "\n"
    "Use -- before an input whose name starts with a dash.\n";

namespace {

[[noreturn]] void invalid(const std::string& message, const std::string& argument) {
    throw Error("invalid_arguments", message, {{"argument", argument}});
}

double number(const std::string& flag, const std::string& text) {
    // strtod also accepts hex, "inf" and leading blanks; the contract does not.
    if (text.empty() || text.find_first_not_of("0123456789.-+eE") != std::string::npos) {
        invalid(flag + " requires a number", flag);
    }
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (end != text.c_str() + text.size()) invalid(flag + " requires a number", flag);
    return value;
}

}  // namespace

Arguments parse_arguments(const std::vector<std::string>& arguments) {
    static const std::set<std::string> switches = {"--orientation", "--no-orientation", "--recursive", "--overwrite",
                                                   "--fail-fast",   "--verify",         "--version",   "--capabilities",
                                                   "--help"};
    static const std::set<std::string> valued = {"--model",  "--model-dir",  "--threads", "--to",       "--output",
                                                 "--output-dir", "--request", "--protocol", "--log-level"};
    Arguments result;
    std::set<std::string> seen;
    std::vector<std::string> positional;
    std::vector<std::pair<const NumericOption*, double>> numbers;
    bool only_positional = false;

    for (std::size_t i = 0; i < arguments.size(); ++i) {
        std::string flag = arguments[i];
        if (!valid_utf8(flag)) invalid("Arguments must be valid UTF-8", "");
        if (only_positional || flag == "-" || flag.empty() || flag[0] != '-') {
            positional.push_back(flag);
            continue;
        }
        if (flag == "--") {
            only_positional = true;
            continue;
        }
        if (flag == "-o") flag = "--output";
        if (flag == "-h") flag = "--help";
        const NumericOption* numeric = nullptr;
        for (const auto& option : numeric_options()) {
            if (flag == option.flag) numeric = &option;
        }
        if (!numeric && !switches.count(flag) && !valued.count(flag)) invalid("Unknown option: " + flag, flag);
        if (!seen.insert(flag).second) invalid("Option given more than once: " + flag, flag);
        if (switches.count(flag)) continue;
        if (++i == arguments.size()) invalid("Missing value for " + flag, flag);
        const std::string& value = arguments[i];
        if (!valid_utf8(value)) invalid("Arguments must be valid UTF-8", flag);
        if (value.empty()) invalid("Empty value for " + flag, flag);
        if (numeric) {
            numbers.emplace_back(numeric, number(flag, value));
        } else if (flag == "--model") {
            if (value != "tiny" && value != "small" && value != "medium") {
                invalid("--model must be tiny, small or medium", flag);
            }
            result.model = value;
            result.model_given = true;
        } else if (flag == "--model-dir") {
            result.model_dir = value;
        } else if (flag == "--threads") {
            if (value.size() > 2 || value.find_first_not_of("0123456789") != std::string::npos || std::stoi(value) > 64) {
                invalid("--threads must be an integer from 0 to 64", flag);
            }
            result.threads = std::stoi(value);
        } else if (flag == "--to") {
            if (value == "text") result.format = Format::text;
            else if (value == "json") result.format = Format::json;
            else if (value == "jsonl") result.format = Format::jsonl;
            else invalid("--to must be text, json or jsonl", flag);
        } else if (flag == "--output") {
            result.output = value;
        } else if (flag == "--output-dir") {
            result.output_dir = value;
        } else if (flag == "--request") {
            if (!to_path(value).is_absolute()) invalid("--request requires an absolute path", flag);
            result.request = value;
        } else if (flag == "--protocol") {
            if (value != "stdio") invalid("--protocol must be stdio", flag);
        } else if (flag == "--log-level") {
            if (value == "error") result.log_level = LogLevel::error;
            else if (value == "warn") result.log_level = LogLevel::warn;
            else if (value == "info") result.log_level = LogLevel::info;
            else if (value == "debug") result.log_level = LogLevel::debug;
            else invalid("--log-level must be error, warn, info or debug", flag);
        }
    }

    const auto given = [&](const char* flag) { return seen.count(flag) > 0; };
    const auto allow = [&](std::set<std::string> flags) {
        flags.insert("--log-level");
        for (const auto& flag : seen) {
            if (!flags.count(flag)) invalid(flag + " cannot be used with this command", flag);
        }
    };
    const auto no_input = [&]() {
        if (!positional.empty()) invalid("Unexpected argument: " + positional[0], positional[0]);
    };

    if (given("--help")) {
        allow({"--help"});
        result.command = Command::help;
        return result;
    }
    if (given("--version")) {
        allow({"--version"});
        no_input();
        result.command = Command::version;
        return result;
    }
    if (given("--capabilities")) {
        allow({"--capabilities", "--verify", "--model-dir"});
        no_input();
        result.command = Command::capabilities;
        result.verify = given("--verify");
        return result;
    }

    // A file named like a command is still reachable as ./ocr or after "ocr".
    std::string command = "ocr";
    static const std::set<std::string> commands = {"ocr", "detect", "recognize", "serve", "verify"};
    const bool explicit_command = !positional.empty() && commands.count(positional[0]);
    if (explicit_command) {
        command = positional[0];
        positional.erase(positional.begin());
    }
    if (command == "verify") {
        allow({"--model", "--model-dir"});
        no_input();
        result.command = Command::verify;
        return result;
    }

    const bool serving = command == "serve";
    if (given("--verify")) invalid("--verify requires --capabilities", "--verify");
    if (given("--protocol") && !serving) invalid("--protocol cannot be used with this command", "--protocol");
    if (!serving) result.task = *parse_task(command);
    if (given("--orientation") && given("--no-orientation")) {
        invalid("--orientation and --no-orientation are mutually exclusive", "--no-orientation");
    }
    for (const char* flag : {"--orientation", "--no-orientation"}) {
        if (given(flag) && !option_applies("orientation", result.task)) {
            invalid(std::string(flag) + " cannot be used with this command", flag);
        }
    }
    result.options.orientation = !given("--no-orientation");
    for (const auto& [option, value] : numbers) {
        if (!option_applies(option->name, result.task)) {
            invalid(std::string(option->flag) + " cannot be used with this command", option->flag);
        }
        set_numeric(result.options, *option, value);
    }

    if (serving) {
        no_input();
        for (const char* flag : {"--to", "--output", "--output-dir", "--request", "--recursive", "--overwrite", "--fail-fast"}) {
            if (given(flag)) invalid(std::string(flag) + " cannot be used with this command", flag);
        }
        result.command = Command::serve;
        return result;
    }

    result.recursive = given("--recursive");
    result.overwrite = given("--overwrite");
    result.fail_fast = given("--fail-fast");
    if (result.request) {
        no_input();
        if (command != "ocr") invalid("--request names its own method; use it without a command", "--request");
        if (!numbers.empty() || given("--orientation") || given("--no-orientation")) {
            invalid("OCR options belong inside the request file", "--request");
        }
        for (const char* flag : {"--recursive", "--output-dir", "--overwrite", "--fail-fast"}) {
            if (given(flag)) invalid(std::string(flag) + " requires a directory input", flag);
        }
        return result;
    }
    if (positional.empty()) invalid("An image, a directory or - is required", "");
    if (positional.size() > 1) invalid("Unexpected argument: " + positional[1], positional[1]);
    if (positional[0].empty()) invalid("The input path is empty", "");
    if (looks_like_url(positional[0])) invalid("URLs are not supported", positional[0]);
    if (result.format == Format::text && result.task == Task::detect) {
        invalid("detect has no text output; use --to json", "--to");
    }
    if (result.output && result.output_dir) invalid("--output and --output-dir are mutually exclusive", "--output-dir");
    if (result.overwrite && !result.output_dir) invalid("--overwrite requires --output-dir", "--overwrite");
    result.input = positional[0];
    return result;
}

}  // namespace paddle_ocr
