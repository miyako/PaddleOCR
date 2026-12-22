// Dependency-free unit tests for everything that does not need a model.
#include "paddle_ocr/arguments.h"
#include "paddle_ocr/engine.h"
#include "paddle_ocr/image_header.h"
#include "paddle_ocr/model_registry.h"
#include "paddle_ocr/reading_order.h"
#include "paddle_ocr/request_handler.h"

#include <fstream>
#include <functional>
#include <iostream>
#include <random>

using namespace paddle_ocr;
namespace fs = std::filesystem;

namespace {

int failures = 0;

void check(bool condition, const char* text, int line) {
    if (condition) return;
    ++failures;
    std::cerr << "line " << line << ": " << text << "\n";
}
#define CHECK(condition) check((condition), #condition, __LINE__)

std::string code_of(const std::function<void()>& body) {
    try {
        body();
    } catch (const Error& error) {
        return error.code();
    }
    return "";
}
#define CHECK_CODE(code, ...) check(code_of([&] { __VA_ARGS__; }) == (code), "throws " code ": " #__VA_ARGS__, __LINE__)

TextLine line(const std::string& text, float x, float y, float w, float h, int angle = 0) {
    TextLine result;
    result.text = text;
    result.angle = angle;
    result.box = {{{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}}};
    return result;
}

std::string read_order(std::vector<TextLine> lines, int width = 1000, int height = 1000) {
    OcrResult result;
    result.width = width, result.height = height;
    result.lines = std::move(lines);
    assemble(result);
    return result.text;
}

void test_reading_order() {
    CHECK(read_order({}) == "");
    CHECK(read_order({line("b", 0, 100, 100, 20), line("a", 0, 0, 100, 20)}) == "a\nb");
    // A slightly skewed row stays one row, left to right.
    CHECK(read_order({line("c", 400, 10, 100, 20), line("a", 0, 0, 100, 20), line("b", 200, 5, 100, 20)}) == "a b c");
    // Text inside a line is never rewritten.
    CHECK(read_order({line("日本語 ABC", 0, 0, 100, 20)}) == "日本語 ABC");

    std::vector<TextLine> page = {line("Title", 100, 0, 800, 30)};
    for (int i = 0; i < 4; ++i) {
        page.push_back(line("R" + std::to_string(i), 520, 100.0f + i * 40, 400, 20));
        page.push_back(line("L" + std::to_string(i), 20, 102.0f + i * 40, 400, 20));
    }
    page.push_back(line("Footer", 100, 900, 800, 30));
    CHECK(read_order(page) == "Title\nL0\nL1\nL2\nL3\nR0\nR1\nR2\nR3\nFooter");

    // The same page upside down reads the same.
    std::vector<TextLine> flipped = page;
    for (auto& item : flipped) {
        item.angle = 180;
        for (auto& p : item.box) p = {1000 - p.x, 1000 - p.y};
    }
    CHECK(read_order(flipped) == read_order(page));

    // Prices beside items are a table, not a column.
    std::vector<TextLine> receipt;
    for (int i = 0; i < 4; ++i) {
        receipt.push_back(line("item" + std::to_string(i), 20, i * 40.0f, 300, 20));
        receipt.push_back(line("$" + std::to_string(i), 700, i * 40.0f, 60, 20));
    }
    CHECK(read_order(receipt) == "item0 $0\nitem1 $1\nitem2 $2\nitem3 $3");

    // Three columns.
    std::vector<TextLine> three;
    for (int i = 0; i < 3; ++i) {
        for (int c = 0; c < 3; ++c) three.push_back(line(std::string(1, char('A' + c)) + std::to_string(i), c * 330.0f, i * 40.0f, 280, 20));
    }
    CHECK(read_order(three) == "A0\nA1\nA2\nB0\nB1\nB2\nC0\nC1\nC2");

    // Input order never matters.
    std::mt19937 random(7);
    for (int i = 0; i < 20; ++i) {
        std::shuffle(page.begin(), page.end(), random);
        CHECK(read_order(page) == "Title\nL0\nL1\nL2\nL3\nR0\nR1\nR2\nR3\nFooter");
    }
}

void test_arguments() {
    const auto parse = [](std::vector<std::string> values) { return parse_arguments(values); };
    CHECK(parse({"a.png"}).input == "a.png");
    CHECK(parse({"ocr", "ocr"}).input == "ocr");
    CHECK(parse({"--", "-x.png"}).input == "-x.png");
    CHECK(parse({"detect", "-"}).task == Task::detect);
    CHECK(parse({"a", "--model", "tiny", "--threads", "4"}).threads == 4);
    CHECK(parse({"a", "--no-orientation"}).options.orientation == false);
    CHECK(parse({"a", "--det-limit-side", "960"}).options.det_limit_side == 960);
    CHECK(parse({"serve"}).command == Command::serve);
    CHECK(parse({"serve", "--protocol", "stdio"}).command == Command::serve);
    CHECK(parse({"--version"}).command == Command::version);
    CHECK(parse({"C:\\scan.png"}).input == "C:\\scan.png");
    const std::vector<std::vector<std::string>> bad = {
        {}, {"a", "b"}, {""}, {"a", "--nope"}, {"a", "--model"}, {"a", "--model", "large"}, {"a", "--model", ""},
        {"a", "--model", "tiny", "--model", "tiny"}, {"a", "-o", "x", "--output", "y"}, {"a", "--to", "xml"},
        {"a", "--threads", "65"}, {"a", "--threads", "-1"}, {"a", "--det-thresh", "0x1"}, {"a", "--det-thresh", "nan"},
        {"a", "--orientation", "--no-orientation"}, {"detect", "a", "--rec-batch-size", "2"}, {"detect", "a", "--to", "text"},
        {"recognize", "a", "--det-thresh", "0.2"}, {"serve", "a"}, {"serve", "--to", "json"}, {"serve", "--protocol", "http"},
        {"https://example.com/a.png"}, {"file:///a.png"}, {"--request", "relative.json"}, {"a", "--protocol", "stdio"},
        {"a", "--verify"}, {"--version", "a"}, {"--version", "--model", "tiny"}, {"verify", "a"},
        {"a", "-o", "x", "--output-dir", "y"}, {"a", "--overwrite"}, {"detect", "a", "--no-orientation"}, {"\xff.png"}};
    for (const auto& arguments : bad) CHECK_CODE("invalid_arguments", parse(arguments));
    CHECK_CODE("invalid_options", parse({"a", "--det-thresh", "2"}));
    CHECK_CODE("invalid_options", parse({"a", "--rec-batch-size", "2.5"}));
}

void test_protocol() {
    const OcrOptions defaults;
#ifdef _WIN32
    const std::string absolute = "C:/x.png";
#else
    const std::string absolute = "/x.png";
#endif
    const auto parse = [&](const std::string& text) { return parse_ocr_request(parse_object(text), defaults); };
    const auto request = [&](const std::string& extra, const std::string& input) {
        return "{\"protocol\":1,\"id\":1,\"method\":\"ocr\",\"input\":" + input + extra + "}";
    };
    const std::string path = "{\"path\":\"" + absolute + "\"}";
    CHECK(parse(request("", path)).path == absolute);
    CHECK(parse(request("", "{\"base64\":\"aGk=\"}")).bytes == "hi");
    CHECK(parse(request(",\"options\":{\"detLimitSide\":960}", path)).options.det_limit_side == 960);
    for (const auto& text : {
             std::string("nope"), std::string("[]"), std::string("{\"protocol\":2}"), std::string("{\"a\":1,\"a\":2}"),
             std::string("{\"protocol\":1,\"method\":\"fly\"}"), std::string("\xff"), std::string(200, '['),
             request("", "{}"), request("", "{\"path\":\"/a\",\"base64\":\"aGk=\"}"), request("", "{\"path\":\"a.png\"}"),
             request("", "{\"path\":\"http://x/a\"}"), request("", "{\"path\":1}"), request("", "{\"url\":\"/a\"}"),
             request("", "{\"base64\":\"a\"}"), request("", "{\"base64\":\"a===\"}"), request("", "{\"base64\":\"aG!=\"}"),
             request(",\"modelDir\":\"/m\"", path), request(",\"output\":\"text\"", path)}) {
        CHECK_CODE("invalid_request", parse(text));
    }
    for (const char* options : {"{\"modelDir\":\"/m\"}", "{\"detThresh\":\"1\"}", "{\"detThresh\":9}",
                                "{\"orientation\":1}", "{\"recBatchSize\":1.5}", "[]"}) {
        CHECK_CODE("invalid_options", parse(request(std::string(",\"options\":") + options, path)));
    }

    OcrResult result;
    result.width = 10, result.height = 5, result.text = "é\n\"";
    result.lines.push_back(line("é", 1, 2, 3, 4));
    result.lines[0].score = 0.9876f;
    const std::string output = dump(success_response(Json(3), result_object(result, Task::ocr)));
    CHECK(output == "{\"protocol\":1,\"id\":3,\"ok\":true,\"value\":{\"width\":10,\"height\":5,\"text\":\"é\\n\\\"\","
                    "\"lines\":[{\"text\":\"é\",\"score\":0.9876,\"detScore\":null,\"angle\":0,"
                    "\"box\":[[1,2],[4,2],[4,6],[1,6]]}],\"elapsedMs\":0}}");
    CHECK(dump(result_object(result, Task::detect)).find("text") == std::string::npos);
    CHECK(dump(error_response(Json(nullptr), Error("x", "y"))) ==
          "{\"protocol\":1,\"id\":null,\"ok\":false,\"error\":{\"code\":\"x\",\"message\":\"y\",\"details\":{}}}");
}

std::string png_header(std::uint32_t width, std::uint32_t height) {
    const auto word = [](std::uint32_t v) {
        return std::string{char(v >> 24), char(v >> 16), char(v >> 8), char(v)};
    };
    const std::string crc(4, '\0');
    return std::string("\x89PNG\r\n\x1a\n", 8) + word(13) + "IHDR" + word(width) + word(height) +
           std::string("\x08\x02\0\0\0", 5) + crc + word(0) + "IEND" + crc;
}

void test_image_header() {
    CHECK(inspect_image(png_header(10, 20)).width == 10);
    CHECK_CODE("decode_failed", inspect_image(png_header(0, 20)));
    CHECK_CODE("decode_failed", inspect_image(png_header(10001, 10000)));
    CHECK(inspect_image(png_header(10000, 10000)).height == 10000);
    CHECK_CODE("decode_failed", inspect_image(png_header(0xffffffff, 0xffffffff)));
    CHECK_CODE("decode_failed", inspect_image(""));
    CHECK_CODE("decode_failed", inspect_image("GIF89a..................."));
    CHECK_CODE("decode_failed", inspect_image("%PDF-1.7"));
    // Every truncation of a valid header is an error, never an overread.
    const std::string whole = png_header(10, 20);
    for (std::size_t size = 0; size < whole.size() - 4; ++size) {
        CHECK_CODE("decode_failed", inspect_image(std::string_view(whole).substr(0, size)));
    }
    std::mt19937 random(11);
    for (const std::string& magic : {std::string("\xff\xd8\xff\xe0"), std::string("BM"), std::string("II*\0", 4),
                                     std::string("MM\0*", 4), std::string("RIFF\x40\0\0\0WEBPVP8X", 16)}) {
        for (int i = 0; i < 2000; ++i) {
            std::string bytes = magic;
            while (bytes.size() < 80) bytes += char(random());
            const std::string code = code_of([&] { inspect_image(bytes); });
            CHECK(code.empty() || code == "decode_failed");
        }
    }
}

void write(const fs::path& path, const std::string& bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << bytes;
}

void test_registry() {
    CHECK(sha256_hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(sha256_hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(sha256_hex(std::string(1000000, 'a')) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");

    const fs::path root = fs::temp_directory_path() / ("paddle-ocr-test-" + std::to_string(std::random_device{}()));
    const auto manifest = [&](const std::string& path, const std::string& bytes, const std::string& extra = "") {
        const std::string files = "[{\"path\":\"" + path + "\",\"size\":" + std::to_string(bytes.size()) +
                                  ",\"sha256\":\"" + sha256_hex(bytes) + "\"}]";
        write(root / "models.json",
              "{\"schema\":1,\"models\":[{\"tier\":\"small\",\"detector\":\"d\",\"recognizer\":\"r\","
              "\"languages\":[\"en\",\"ja\"],\"files\":" + files + "}]," + extra +
                  "\"orientation\":{\"path\":\"o\",\"files\":" + files + "}}");
    };
    const std::string directory = to_utf8(root);
    CHECK_CODE("model_missing", ModelRegistry::open(directory));
    write(root / "d/w", "weights");
    manifest("d/w", "weights");
    const auto registry = ModelRegistry::open(directory);
    CHECK(registry.require("small").japanese);
    CHECK(registry.verify("small")["models"][0]["bytes"] == 7);
    CHECK_CODE("model_missing", registry.require("medium"));
    CHECK_CODE("model_missing", registry.verify("tiny"));
    write(root / "d/w", "Weights");  // same size, different content
    CHECK(registry.require("small").tier == "small");
    CHECK_CODE("model_integrity_failed", registry.verify(""));
    write(root / "d/w", "short");
    CHECK_CODE("model_integrity_failed", registry.require("small"));
    fs::remove(root / "d/w");
    CHECK_CODE("model_missing", registry.require("small"));
    for (const char* path : {"../w", "/w", "d/../../w", "d\\\\w", "C:w", "./w", "d//../w", ""}) {
        manifest(path, "x");
        CHECK_CODE("model_missing", ModelRegistry::open(directory));
    }
    for (const char* text : {"", "[]", "{}", "{\"schema\":2}", "{\"schema\":1,\"models\":5}"}) {
        write(root / "models.json", text);
        CHECK_CODE("model_missing", ModelRegistry::open(directory));
    }
#ifndef _WIN32
    fs::create_directory_symlink(root.parent_path(), root / "link");
    CHECK_CODE("model_missing", contained_path(root, "link/w"));
#endif
    fs::remove_all(root);
}

void test_text() {
    CHECK(valid_utf8("日本語 🙂"));
    for (const char* bad : {"\xc0\x80", "\xed\xa0\x80", "\xe3\x81", "\xf5\x80\x80\x80", "\x80"}) CHECK(!valid_utf8(bad));
    CHECK(decode_base64("AAEC/w==") == std::string("\0\1\2\xff", 4));
    CHECK(looks_like_url("http://x"));
    CHECK(!looks_like_url("C://x"));
    CHECK(!looks_like_url("a b://x"));
}

}  // namespace

int main() {
    test_reading_order();
    test_arguments();
    test_protocol();
    test_image_header();
    test_registry();
    test_text();
    CHECK(inference_available() == bool(PADDLE_OCR_INFERENCE));
    if (failures) std::cerr << failures << " checks failed\n";
    return failures ? 1 : 0;
}
