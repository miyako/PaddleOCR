#include "paddle_ocr/image_header.h"

#include "paddle_ocr/types.h"

namespace paddle_ocr {
namespace {

[[noreturn]] void fail(const std::string& reason, Error::Details details = {}) {
    details.insert(details.begin(), {"field", "input"});
    throw Error("decode_failed", reason, std::move(details));
}

// Every read is bounds-checked: running off the end means a truncated file.
class Reader {
public:
    Reader(std::string_view bytes, bool big) : bytes_(bytes), big_(big) {}
    std::uint32_t get(std::size_t offset, int size) const {
        if (offset > bytes_.size() || bytes_.size() - offset < std::size_t(size)) fail("Image data is truncated");
        std::uint32_t value = 0;
        for (int i = 0; i < size; ++i) {
            const auto byte = static_cast<unsigned char>(bytes_[offset + (big_ ? i : size - 1 - i)]);
            value = value << 8 | byte;
        }
        return value;
    }
    std::uint32_t u8(std::size_t offset) const { return get(offset, 1); }
    std::uint32_t u16(std::size_t offset) const { return get(offset, 2); }
    std::uint32_t u32(std::size_t offset) const { return get(offset, 4); }

    std::string_view tag(std::size_t offset) const {
        get(offset, 4);
        return bytes_.substr(offset, 4);
    }

private:
    std::string_view bytes_;
    bool big_;
};

ImageHeader png(std::string_view bytes) {
    const Reader read(bytes, true);
    if (read.tag(12) != "IHDR") fail("Malformed PNG header");
    ImageHeader header{"png", read.u32(16), read.u32(20), (read.u8(25) & 4) != 0};
    // libpng tolerates a missing tail; require the chunk chain to reach IEND.
    for (std::size_t offset = 8;;) {
        const std::size_t length = read.u32(offset);
        const auto type = read.tag(offset + 4);
        if (type == "tRNS") header.alpha = true;
        if (length > bytes.size() || offset + 12 + length > bytes.size()) fail("Image data is truncated");
        if (type == "IEND") return header;
        offset += 12 + length;
    }
}

ImageHeader jpeg(std::string_view bytes) {
    const Reader read(bytes, true);
    ImageHeader header{"jpeg", 0, 0, false};
    std::size_t offset = 2;
    for (;;) {
        if (read.u8(offset) != 0xff) fail("Malformed JPEG marker");
        const auto marker = read.u8(offset + 1);
        if (marker == 0xff) {
            ++offset;
            continue;
        }
        offset += 2;
        if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd7)) continue;
        if (marker == 0xd9) fail("JPEG contains no image data");
        if (marker == 0xda) break;
        const bool frame = marker >= 0xc0 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 && marker != 0xcc;
        if (frame) {
            header.height = read.u16(offset + 3);
            header.width = read.u16(offset + 5);
        }
        const auto length = read.u16(offset);
        if (length < 2) fail("Malformed JPEG segment");
        offset += length;
    }
    // libjpeg fills a truncated scan with grey and only warns. Inside entropy
    // data 0xff is always stuffed, so a genuine end marker is unambiguous.
    if (bytes.find("\xff\xd9", offset) == std::string_view::npos) fail("Image data is truncated");
    return header;
}

ImageHeader bmp(std::string_view bytes) {
    const Reader read(bytes, false);
    const auto size = read.u32(14);
    if (size == 12) return {"bmp", read.u16(18), read.u16(20), false};
    const auto height = static_cast<std::int32_t>(read.u32(22));
    return {"bmp", static_cast<std::int32_t>(read.u32(18)), height < 0 ? -std::int64_t(height) : height, false};
}

ImageHeader webp(std::string_view bytes) {
    const Reader read(bytes, false);
    if (std::uint64_t(read.u32(4)) + 8 > bytes.size()) fail("Image data is truncated");
    const auto type = read.tag(12);
    if (type == "VP8X") {
        return {"webp", 1 + std::int64_t(read.get(24, 3)), 1 + std::int64_t(read.get(27, 3)), (read.u8(20) & 0x10) != 0};
    }
    if (type == "VP8L") {
        const auto packed = read.u32(21);
        return {"webp", 1 + std::int64_t(packed & 0x3fff), 1 + std::int64_t(packed >> 14 & 0x3fff),
                (packed >> 28 & 1) != 0};
    }
    if (type == "VP8 ") return {"webp", read.u16(26) & 0x3fff, read.u16(28) & 0x3fff, false};
    fail("Malformed WebP header");
}

ImageHeader tiff(std::string_view bytes) {
    const Reader read(bytes, bytes[0] == 'M');
    const std::size_t directory = read.u32(4);  // the first page; later pages are ignored
    ImageHeader header{"tiff", 0, 0, false};
    const auto count = read.u16(directory);
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::size_t entry = directory + 2 + 12 * i;
        const auto tag = read.u16(entry);
        const auto value = read.u16(entry + 2) == 3 ? read.u16(entry + 8) : read.u32(entry + 8);
        if (tag == 256) header.width = value;
        if (tag == 257) header.height = value;
        if (tag == 338) header.alpha = true;  // ExtraSamples
    }
    return header;
}

bool starts_with(std::string_view bytes, std::string_view prefix) { return bytes.substr(0, prefix.size()) == prefix; }

}  // namespace

ImageHeader inspect_image(std::string_view bytes) {
    using namespace std::string_view_literals;
    ImageHeader header{};
    if (starts_with(bytes, "\x89PNG\r\n\x1a\n"sv)) {
        header = png(bytes);
    } else if (starts_with(bytes, "\xff\xd8\xff"sv)) {
        header = jpeg(bytes);
    } else if (starts_with(bytes, "BM"sv)) {
        header = bmp(bytes);
    } else if (starts_with(bytes, "RIFF"sv) && bytes.size() >= 16 && bytes.substr(8, 4) == "WEBP") {
        header = webp(bytes);
    } else if (starts_with(bytes, "II*\0"sv) || starts_with(bytes, "MM\0*"sv)) {
        header = tiff(bytes);
    } else {
        fail("Unsupported image format");
    }
    if (header.width <= 0 || header.height <= 0) fail("Image has no pixels");
    if (header.width > Limits::max_pixels / header.height) {
        fail("Image exceeds the decoded pixel limit",
             {{"width", std::to_string(header.width)},
              {"height", std::to_string(header.height)},
              {"maximumPixels", std::to_string(Limits::max_pixels)}});
    }
    return header;
}

}  // namespace paddle_ocr
