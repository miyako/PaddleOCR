#include "paddle_ocr/engine.h"
#include "paddle_ocr/image_header.h"
#include "paddle_ocr/platform.h"

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

namespace paddle_ocr {
namespace {

[[noreturn]] void undecodable() {
    throw Error("decode_failed", "Image could not be decoded", {{"field", "input"}});
}

// Transparent pixels show the page behind them; IMREAD_COLOR would expose
// whatever colour (often black) they carry and hide dark text.
cv::Mat flatten(const cv::Mat& source) {
    cv::Mat eight = source;
    if (source.depth() == CV_16U) source.convertTo(eight, CV_8U, 1.0 / 257);
    if (eight.depth() != CV_8U) return {};
    if (eight.channels() == 1) {
        cv::Mat color;
        cv::cvtColor(eight, color, cv::COLOR_GRAY2BGR);
        return color;
    }
    if (eight.channels() == 3) return eight;
    if (eight.channels() != 4) return {};
    cv::Mat color(eight.rows, eight.cols, CV_8UC3);
    for (int y = 0; y < eight.rows; ++y) {
        const auto* in = eight.ptr<unsigned char>(y);
        auto* out = color.ptr<unsigned char>(y);
        for (int x = 0; x < eight.cols; ++x, in += 4, out += 3) {
            const int alpha = in[3];
            for (int c = 0; c < 3; ++c) out[c] = static_cast<unsigned char>((in[c] * alpha + 255 * (255 - alpha) + 127) / 255);
        }
    }
    return color;
}

}  // namespace

Image decode_image(std::string_view bytes) {
    const ImageHeader header = inspect_image(bytes);
    const cv::Mat encoded(1, int(bytes.size()), CV_8UC1, const_cast<char*>(bytes.data()));
    cv::Mat pixels;
    const ScopedSilence silence;
    try {
        // IMREAD_COLOR applies EXIF orientation; IMREAD_UNCHANGED does not.
        pixels = header.alpha ? flatten(cv::imdecode(encoded, cv::IMREAD_UNCHANGED))
                              : cv::imdecode(encoded, cv::IMREAD_COLOR);
    } catch (const cv::Exception&) {
        undecodable();
    }
    if (pixels.empty() || pixels.type() != CV_8UC3) undecodable();
    if (std::int64_t(pixels.cols) * pixels.rows != header.width * header.height) undecodable();
    return {pixels.cols, pixels.rows, std::make_shared<const cv::Mat>(std::move(pixels))};
}

}  // namespace paddle_ocr
