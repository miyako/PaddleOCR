// Reads format, dimensions and completeness from raw bytes, before any decoder
// allocates memory. Only formats recognized here ever reach a decoder.
#pragma once

#include <cstdint>
#include <string_view>

namespace paddle_ocr {

struct ImageHeader {
    const char* format;
    std::int64_t width;
    std::int64_t height;
    bool alpha;  // the decoder must preserve transparency so it can be flattened
};

// Throws decode_failed for unknown, truncated, empty or oversized images.
ImageHeader inspect_image(std::string_view bytes);

}  // namespace paddle_ocr
