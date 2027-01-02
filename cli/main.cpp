#include "paddle_ocr/commands.h"
#include "paddle_ocr/request_handler.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <string_view>

namespace {

constexpr std::string_view kVersion = "21.0.2";

int fail(const paddle_ocr::Error& error) {
    paddle_ocr::write_stderr(paddle_ocr::dump(paddle_ocr::error_response({}, error)) + "\n");
    return paddle_ocr::exit_code(error);
}

int run(const std::vector<std::string>& arguments) {
    try {
        paddle_ocr::sanitize_environment();
        paddle_ocr::reserve_stdout();
        return paddle_ocr::run(paddle_ocr::parse_arguments(arguments), std::string(kVersion));
    } catch (const paddle_ocr::Error& error) {
        return fail(error);
    } catch (const std::bad_alloc&) {
        return fail(paddle_ocr::Error("inference_failed", "Not enough memory"));
    } catch (const std::exception& error) {
        paddle_ocr::log(paddle_ocr::LogLevel::debug, error.what());
        return fail(paddle_ocr::Error("io_failed", "Unexpected failure"));
    }
}

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    std::vector<std::string> arguments;
    for (int i = 1; i < argc; ++i) {
        const int size = WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, nullptr, 0, nullptr, nullptr);
        std::string text(size > 0 ? std::size_t(size) : 1, '\0');
        WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, text.data(), size, nullptr, nullptr);
        text.pop_back();
        arguments.push_back(std::move(text));
    }
    return run(arguments);
}
#else
int main(int argc, char** argv) { return run(std::vector<std::string>(argv + 1, argv + argc)); }
#endif
