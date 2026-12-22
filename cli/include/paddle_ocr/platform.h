// Filesystem, environment and stream primitives that differ by platform.
#pragma once

#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>

namespace paddle_ocr {

bool valid_utf8(std::string_view value);
std::filesystem::path to_path(const std::string& utf8);
std::string to_utf8(const std::filesystem::path& path);
std::filesystem::path executable_path();
const char* target_name();
int performance_cores();

// Removes inherited variables that would silently reconfigure Paddle or glog.
void sanitize_environment();

// Keeps the real stdout for protocol output and points fd 1 at stderr, so no
// library printf can ever contaminate the machine-readable stream.
void reserve_stdout();
void write_stdout(std::string_view bytes);
void write_stderr(std::string_view bytes);

// Operational messages only: never recognized text, image content or paths.
enum class LogLevel { error, warn, info, debug };
void set_log_level(LogLevel level);
void log(LogLevel level, const std::string& message);

// Image codecs print to stderr directly, where callers expect one JSON object.
// Discards that output for the current scope unless the level is debug.
class ScopedSilence {
public:
    ScopedSilence();
    ~ScopedSilence();
    ScopedSilence(const ScopedSilence&) = delete;
    ScopedSilence& operator=(const ScopedSilence&) = delete;

private:
    int saved_ = -1;
};

// Throws io_failed / decode_failed naming the limit; checks size before reading.
std::string read_file(const std::filesystem::path& path, std::size_t limit);
std::string read_stdin(std::size_t limit);
// Returns whatever is available, blocking only while nothing is; 0 means EOF.
std::size_t read_some(char* data, std::size_t size);
// Writes a sibling temporary file, then renames it over the destination.
void write_file(const std::filesystem::path& path, std::string_view bytes);

// Paddle opens model files with narrow paths, which cannot represent every
// Windows install folder. Loading relative names from inside the directory can.
class ScopedDirectory {
public:
    explicit ScopedDirectory(const std::filesystem::path& directory);
    ~ScopedDirectory();
    ScopedDirectory(const ScopedDirectory&) = delete;
    ScopedDirectory& operator=(const ScopedDirectory&) = delete;

private:
    std::filesystem::path previous_;
};

}  // namespace paddle_ocr
