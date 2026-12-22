// Value types shared by every layer. Nothing here depends on Paddle or OpenCV.
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace paddle_ocr {

// The error code is the compatibility contract; the message is diagnostic.
class Error : public std::runtime_error {
public:
    using Details = std::vector<std::pair<std::string, std::string>>;
    Error(std::string code, const std::string& message, Details details = {})
        : std::runtime_error(message), code_(std::move(code)), details_(std::move(details)) {}
    const std::string& code() const { return code_; }
    const Details& details() const { return details_; }

private:
    std::string code_;
    Details details_;
};

struct Point {
    float x = 0;
    float y = 0;
};
using Box = std::array<Point, 4>;  // clockwise, starting at the image's top-left corner

struct TextLine {
    std::string text;                // UTF-8, exactly as recognized
    std::optional<float> score;      // recognition confidence
    std::optional<float> det_score;  // detector confidence
    std::optional<int> angle;        // 0 or 180; empty when orientation is disabled
    Box box{};
};

enum class Task { ocr, detect, recognize };

struct OcrResult {
    int width = 0;
    int height = 0;
    std::string text;
    std::vector<TextLine> lines;
    std::int64_t elapsed_ms = 0;
};

struct Limits {
    static constexpr std::size_t max_input_bytes = 64u * 1024 * 1024;
    static constexpr std::int64_t max_pixels = 100'000'000;
    static constexpr std::size_t max_frame_bytes = 64u * 1024 * 1024;
};

struct OcrOptions {
    bool orientation = true;
    int det_limit_side = 1536;
    float det_thresh = 0.3f;
    float det_box_thresh = 0.6f;
    float det_unclip_ratio = 1.5f;
    float rec_score_thresh = 0.0f;
    int rec_batch_size = 1;  // larger batches only add padding on a CPU
};

}  // namespace paddle_ocr
