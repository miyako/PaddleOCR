#include "paddle_ocr/platform.h"

#include "paddle_ocr/types.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
extern char** environ;
#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <sys/sysctl.h>
#endif
#endif

namespace fs = std::filesystem;

namespace paddle_ocr {

bool valid_utf8(std::string_view value) {
    for (std::size_t i = 0; i < value.size();) {
        const auto first = static_cast<unsigned char>(value[i++]);
        if (first <= 0x7f) continue;
        unsigned remaining, codepoint, minimum;
        if (first >= 0xc2 && first <= 0xdf) {
            remaining = 1, codepoint = first & 0x1f, minimum = 0x80;
        } else if (first >= 0xe0 && first <= 0xef) {
            remaining = 2, codepoint = first & 0x0f, minimum = 0x800;
        } else if (first >= 0xf0 && first <= 0xf4) {
            remaining = 3, codepoint = first & 0x07, minimum = 0x10000;
        } else {
            return false;
        }
        if (remaining > value.size() - i) return false;
        while (remaining-- > 0) {
            const auto next = static_cast<unsigned char>(value[i++]);
            if ((next & 0xc0) != 0x80) return false;
            codepoint = (codepoint << 6) | (next & 0x3f);
        }
        if (codepoint < minimum || codepoint > 0x10ffff || (codepoint >= 0xd800 && codepoint <= 0xdfff)) {
            return false;
        }
    }
    return true;
}

fs::path to_path(const std::string& utf8) { return fs::u8path(utf8); }

std::string to_utf8(const fs::path& path) {
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}

fs::path executable_path() {
#if defined(_WIN32)
    std::vector<wchar_t> buffer(32768);
    const DWORD size = GetModuleFileNameW(nullptr, buffer.data(), DWORD(buffer.size()));
    if (size == 0 || size >= buffer.size()) throw Error("io_failed", "Cannot resolve the executable path");
    return fs::path(std::wstring(buffer.data(), size));
#elif defined(__APPLE__)
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buffer(size, '\0');
    if (_NSGetExecutablePath(buffer.data(), &size) != 0) {
        throw Error("io_failed", "Cannot resolve the executable path");
    }
    return fs::canonical(fs::path(buffer.c_str()));
#else
    return fs::canonical("/proc/self/exe");
#endif
}

const char* target_name() {
#if defined(__APPLE__) && defined(__aarch64__)
    return "macos-arm64";
#elif defined(__APPLE__)
    return "macos-x64";
#elif defined(_WIN32)
    return "windows-x64";
#else
    return "linux-x64";
#endif
}

int performance_cores() {
#ifdef __APPLE__
    int count = 0;
    std::size_t size = sizeof count;
    if (sysctlbyname("hw.perflevel0.physicalcpu", &count, &size, nullptr, 0) == 0 && count > 0) return count;
#endif
#ifdef _WIN32
    DWORD bytes = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &bytes);
    std::vector<char> buffer(bytes);
    if (bytes && GetLogicalProcessorInformationEx(
                     RelationProcessorCore,
                     reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data()), &bytes)) {
        // Count only the fastest class so hybrid laptops keep efficiency cores free.
        BYTE best = 0;
        int count = 0;
        for (DWORD offset = 0; offset < bytes;) {
            auto* item = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data() + offset);
            if (item->Processor.EfficiencyClass > best) best = item->Processor.EfficiencyClass, count = 0;
            if (item->Processor.EfficiencyClass == best) ++count;
            offset += item->Size;
        }
        if (count > 0) return count;
    }
#endif
    return int(std::max(1u, std::thread::hardware_concurrency()));
}

void sanitize_environment() {
    static const char* const prefixes[] = {"FLAGS_", "GLOG_", "DNNL_", "ONEDNN_", "MKLDNN_", "OPENCV_"};
    std::vector<std::string> names;
#ifdef _WIN32
    char** entries = _environ;
#else
    char** entries = environ;
#endif
    for (char** entry = entries; entry && *entry; ++entry) {
        for (const char* prefix : prefixes) {
            if (std::strncmp(*entry, prefix, std::strlen(prefix)) == 0) {
                names.emplace_back(*entry, std::strcspn(*entry, "="));
            }
        }
    }
    for (const auto& name : names) {
#ifdef _WIN32
        _putenv_s(name.c_str(), "");
#else
        unsetenv(name.c_str());
#endif
    }
}

namespace {
int output_descriptor = 1;

void write_all(int descriptor, std::string_view bytes) {
    while (!bytes.empty()) {
#ifdef _WIN32
        const int written = _write(descriptor, bytes.data(), unsigned(std::min<std::size_t>(bytes.size(), 1 << 20)));
#else
        const ssize_t written = ::write(descriptor, bytes.data(), bytes.size());
        if (written < 0 && errno == EINTR) continue;
#endif
        if (written <= 0) throw Error("io_failed", "Cannot write to the output stream");
        bytes.remove_prefix(std::size_t(written));
    }
}

[[noreturn]] void too_large(std::size_t limit) {
    throw Error("decode_failed", "Input exceeds the encoded size limit",
                {{"field", "input"}, {"maximumBytes", std::to_string(limit)}});
}
}  // namespace

void reserve_stdout() {
    std::fflush(stdout);
#ifdef _WIN32
    _setmode(0, _O_BINARY);
    _setmode(1, _O_BINARY);
    _setmode(2, _O_BINARY);
    const int saved = _dup(1);
    if (saved < 0 || _dup2(2, 1) != 0) throw Error("io_failed", "Cannot reserve standard output");
    _setmode(saved, _O_BINARY);
#else
    const int saved = ::dup(1);
    if (saved < 0 || ::dup2(2, 1) < 0) throw Error("io_failed", "Cannot reserve standard output");
#endif
    output_descriptor = saved;
}

void write_stdout(std::string_view bytes) { write_all(output_descriptor, bytes); }

void write_stderr(std::string_view bytes) {
    std::fflush(stderr);
    write_all(2, bytes);
}

namespace {
LogLevel threshold = LogLevel::error;
}

void set_log_level(LogLevel level) { threshold = level; }

void log(LogLevel level, const std::string& message) {
    static const char* const names[] = {"error", "warn", "info", "debug"};
    if (level <= threshold) write_stderr("[" + std::string(names[int(level)]) + "] " + message + "\n");
}

namespace {
#ifdef _WIN32
int duplicate(int from) { return _dup(from); }
void redirect(int from, int to) { _dup2(from, to); }
void close_descriptor(int descriptor) { _close(descriptor); }
#else
int duplicate(int from) { return ::dup(from); }
void redirect(int from, int to) { ::dup2(from, to); }
void close_descriptor(int descriptor) { ::close(descriptor); }
#endif
}  // namespace

ScopedSilence::ScopedSilence() {
    if (threshold == LogLevel::debug) return;
#ifdef _WIN32
    const int null = _open("NUL", _O_WRONLY);
#else
    const int null = ::open("/dev/null", O_WRONLY);
#endif
    if (null < 0) return;
    std::fflush(stderr);
    saved_ = duplicate(2);
    if (saved_ >= 0) redirect(null, 2);
    close_descriptor(null);
}

ScopedSilence::~ScopedSilence() {
    if (saved_ < 0) return;
    std::fflush(stderr);
    redirect(saved_, 2);
    close_descriptor(saved_);
}

std::string read_file(const fs::path& path, std::size_t limit) {
    std::error_code error;
    if (!fs::is_regular_file(path, error)) {
        throw Error("io_failed", "Input is not a readable regular file", {{"field", "input"}});
    }
    const auto size = fs::file_size(path, error);
    if (error) throw Error("io_failed", "Cannot determine the input size", {{"field", "input"}});
    if (size > limit) too_large(limit);
    std::ifstream stream(path, std::ios::binary);
    std::string bytes(std::size_t(size), '\0');
    if (!stream || !stream.read(bytes.data(), std::streamsize(size))) {
        throw Error("io_failed", "Cannot read the input file", {{"field", "input"}});
    }
    return bytes;
}

std::size_t read_some(char* data, std::size_t size) {
    for (;;) {
#ifdef _WIN32
        const int count = _read(0, data, unsigned(size));
#else
        const ssize_t count = ::read(0, data, size);
        if (count < 0 && errno == EINTR) continue;
#endif
        if (count < 0) throw Error("io_failed", "Cannot read standard input", {{"field", "stdin"}});
        return std::size_t(count);
    }
}

std::string read_stdin(std::size_t limit) {
    std::string bytes;
    std::vector<char> chunk(1 << 16);
    while (const std::size_t count = read_some(chunk.data(), chunk.size())) {
        if (bytes.size() + count > limit) too_large(limit);
        bytes.append(chunk.data(), count);
    }
    return bytes;
}

void write_file(const fs::path& path, std::string_view bytes) {
    std::random_device random;
    fs::path temporary = path;
    temporary += ".tmp-" + std::to_string(random()) + std::to_string(random());
    std::error_code error;
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        stream.write(bytes.data(), std::streamsize(bytes.size()));
        stream.flush();
        if (!stream) {
            stream.close();
            fs::remove(temporary, error);
            throw Error("io_failed", "Cannot write the output file", {{"field", "output"}});
        }
    }
    fs::rename(temporary, path, error);
    if (error) {
        std::error_code ignored;
        fs::remove(temporary, ignored);
        throw Error("io_failed", "Cannot replace the output file", {{"field", "output"}});
    }
}

ScopedDirectory::ScopedDirectory(const fs::path& directory) : previous_(fs::current_path()) {
    fs::current_path(directory);
}

ScopedDirectory::~ScopedDirectory() {
    std::error_code ignored;
    fs::current_path(previous_, ignored);
}

}  // namespace paddle_ocr
