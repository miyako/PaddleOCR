// Paddle Inference adapter. Pre- and post-processing follow PaddleOCR v3.8.0
// deploy/cpp_infer (Apache-2.0), Copyright (c) 2025 PaddlePaddle Authors;
// modified for paddle-ocr. Unlike upstream, it accepts decoded images, reports
// failures as exceptions and applies every option per request.
#include "detection.h"
#include "paddle_ocr/engine.h"
#include "paddle_ocr/platform.h"

#include <opencv2/imgproc.hpp>
#include <paddle_inference_api.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <exception>
#include <mutex>
#include <numeric>
#include <thread>

namespace paddle_ocr {
namespace {

constexpr int text_height = 48;
constexpr int base_text_width = 320;
constexpr int max_text_width = 3200;
// Bounds one recognition batch: its output holds a probability per dictionary
// entry (18710) for every 8 pixels of width.
constexpr int max_batch_width = 6 * max_text_width;

using Predictor = std::shared_ptr<paddle_infer::Predictor>;

Predictor make_predictor(const std::filesystem::path& directory, int threads) {
    // Relative names keep non-ASCII install paths away from Paddle's narrow file API.
    const ScopedDirectory scope(directory);
    paddle_infer::Config config;
    config.SetModel("inference.json", "inference.pdiparams");
    config.DisableGpu();
#ifdef PADDLE_OCR_ONEDNN
    config.EnableONEDNN();
    config.SetOnednnCacheCapacity(10);
#endif
    config.SetCpuMathLibraryNumThreads(threads);
    config.EnableNewIR(true);
    config.EnableNewExecutor(true);
    config.SetOptimizationLevel(3);
    config.EnableMemoryOptim(true);
    config.DisableGlogInfo();
    auto predictor = paddle_infer::CreatePredictor(config);
    if (!predictor) throw Error("model_missing", "The model could not be loaded");
    return predictor;
}

// Writes one image into a CHW float batch: (value / 255 - mean) / deviation.
void to_chw(const cv::Mat& image, const float (&mean)[3], const float (&deviation)[3], float* out, int stride) {
    const std::size_t plane = std::size_t(stride) * image.rows;
    float table[3][256];
    for (int c = 0; c < 3; ++c) {
        for (int v = 0; v < 256; ++v) table[c][v] = (v / 255.0f - mean[c]) / deviation[c];
    }
    for (int y = 0; y < image.rows; ++y) {
        const auto* in = image.ptr<unsigned char>(y);
        float* row = out + std::size_t(y) * stride;
        for (int x = 0; x < image.cols; ++x, in += 3) {
            for (int c = 0; c < 3; ++c) row[c * plane + x] = table[c][in[c]];
        }
    }
}

constexpr float imagenet_mean[3] = {0.485f, 0.456f, 0.406f};
constexpr float imagenet_deviation[3] = {0.229f, 0.224f, 0.225f};
constexpr float half[3] = {0.5f, 0.5f, 0.5f};

struct Tensor {
    std::vector<int> shape;
    std::vector<float> data;
};

Tensor infer(const Predictor& predictor, const std::vector<int>& shape, const std::vector<float>& input) {
    auto in = predictor->GetInputHandle(predictor->GetInputNames().at(0));
    in->Reshape(shape);
    in->CopyFromCpu(input.data());
    if (!predictor->Run()) throw Error("inference_failed", "Paddle Inference reported a failure");
    auto out = predictor->GetOutputHandle(predictor->GetOutputNames().at(0));
    Tensor result{out->shape(), {}};
    result.data.resize(std::accumulate(result.shape.begin(), result.shape.end(), std::size_t(1),
                                       [](std::size_t a, int b) { return a * std::size_t(b); }));
    if (!result.data.empty()) out->CopyToCpu(result.data.data());
    return result;
}

struct Candidate {
    Box box{};
    std::optional<float> det_score;
    bool whole = false;  // a pre-cropped line: use the image as it is
    int width = 0;
    int height = 0;
    bool vertical = false;
    float ratio() const { return vertical ? float(height) / width : float(width) / height; }
};

Candidate candidate(const Detection& detection) {
    const Box& b = detection.box;
    const auto length = [](Point p, Point q) { return std::hypot(p.x - q.x, p.y - q.y); };
    Candidate c;
    c.box = b;
    c.det_score = detection.score;
    c.width = std::max(1, int(std::max(length(b[0], b[1]), length(b[2], b[3]))));
    c.height = std::max(1, int(std::max(length(b[0], b[3]), length(b[1], b[2]))));
    c.vertical = c.height >= 1.5f * c.width;
    return c;
}

// Straightens the quadrilateral; tall crops are turned a quarter to lie flat.
cv::Mat crop(const cv::Mat& image, const Candidate& c) {
    if (c.whole) return image.clone();
    float left = 1e30f, top = 1e30f, right = 0, bottom = 0;
    for (const Point p : c.box) {
        left = std::min(left, p.x), right = std::max(right, p.x);
        top = std::min(top, p.y), bottom = std::max(bottom, p.y);
    }
    const cv::Rect area = cv::Rect(int(left), int(top), int(right - left) + 1, int(bottom - top) + 1) &
                          cv::Rect(0, 0, image.cols, image.rows);
    cv::Point2f from[4];
    for (int i = 0; i < 4; ++i) from[i] = {c.box[i].x - area.x, c.box[i].y - area.y};
    const cv::Point2f to[4] = {{0, 0}, {float(c.width), 0}, {float(c.width), float(c.height)}, {0, float(c.height)}};
    cv::Mat result;
    cv::warpPerspective(image(area), result, cv::getPerspectiveTransform(from, to), {c.width, c.height},
                        cv::INTER_CUBIC, cv::BORDER_REPLICATE);
    if (c.vertical) cv::rotate(result, result, cv::ROTATE_90_COUNTERCLOCKWISE);
    return result;
}

class PaddleEngine final : public OcrEngine {
public:
    PaddleEngine(const ModelTier& tier, const OrientationModel& orientation, int threads)
        : tier_(tier), orientation_path_(orientation.directory), threads_(resolve_threads(threads)) {}

    void load(Task task, bool orientation) override {
        try {
            if (task != Task::recognize && !detector_) detector_ = make_predictor(tier_.detector, threads_);
            if (task == Task::detect) return;
            if (recognizers_.empty()) {
                load_dictionary();
                recognizers_ = make_workers(tier_.recognizer);
            }
            if (orientation && classifiers_.empty()) classifiers_ = make_workers(orientation_path_);
        } catch (const Error&) {
            throw;
        } catch (const std::exception& error) {
            log(LogLevel::debug, error.what());
            throw Error("model_missing", "The model could not be loaded", {{"model", tier_.tier}});
        }
    }

    OcrResult run(const Image& image, Task task, const OcrOptions& options) override {
        load(task, options.orientation);
        try {
            const cv::Mat& pixels = *image.pixels;
            OcrResult result;
            result.width = image.width;
            result.height = image.height;
            std::vector<Candidate> candidates;
            if (task == Task::recognize) {
                Candidate whole;
                const float right = float(image.width - 1), bottom = float(image.height - 1);
                whole.box = {{{0, 0}, {right, 0}, {right, bottom}, {0, bottom}}};
                whole.whole = true;
                whole.width = image.width, whole.height = image.height;
                candidates.push_back(whole);
            } else {
                for (const auto& detection : detect(pixels, options)) candidates.push_back(candidate(detection));
            }
            if (task == Task::detect) {
                for (const auto& c : candidates) result.lines.push_back({"", {}, c.det_score, {}, c.box});
                return result;
            }
            recognize(pixels, candidates, options, result.lines);
            return result;
        } catch (const Error&) {
            throw;
        } catch (const std::bad_alloc&) {
            throw Error("inference_failed", "Not enough memory to process the image");
        } catch (const std::exception& error) {
            log(LogLevel::debug, error.what());
            throw Error("inference_failed", "The OCR pipeline failed");
        }
    }

private:
    // Text lines are independent, so they are spread over predictor clones
    // (which share weights) instead of relying on a threaded math library:
    // Accelerate offers no thread control and Paddle has no OpenMP on macOS.
    std::vector<Predictor> make_workers(const std::filesystem::path& directory) const {
        std::vector<Predictor> workers = {make_predictor(directory, 1)};
        const ScopedDirectory scope(directory);  // clones read the program file again
        while (int(workers.size()) < threads_) workers.push_back(workers.front()->Clone());
        return workers;
    }

    void load_dictionary() {
        // CTC class 0 is blank; the recognizer appends a space after the file's entries.
        const std::string bytes = read_file(tier_.recognizer / "dict.txt", 4 << 20);
        dictionary_ = {""};
        for (std::size_t start = 0; start < bytes.size();) {
            const std::size_t end = std::min(bytes.find('\n', start), bytes.size());
            dictionary_.push_back(bytes.substr(start, end - start));
            start = end + 1;
        }
        dictionary_.push_back(" ");
    }

    std::vector<Detection> detect(const cv::Mat& image, const OcrOptions& options) {
        cv::Mat source = image;
        if (image.cols + image.rows < 64) {  // too small for the network's stride
            cv::copyMakeBorder(image, source, 0, std::max(0, 32 - image.rows), 0, std::max(0, 32 - image.cols),
                               cv::BORDER_CONSTANT, cv::Scalar(0, 0, 0));
        }
        cv::Mat resized;
        cv::resize(source, resized, detector_size(source.cols, source.rows, options.det_limit_side));
        std::vector<float> input(std::size_t(3) * resized.rows * resized.cols);
        to_chw(resized, imagenet_mean, imagenet_deviation, input.data(), resized.cols);
        Tensor output = infer(detector_, {1, 3, resized.rows, resized.cols}, input);
        if (output.shape != std::vector<int>{1, 1, resized.rows, resized.cols}) {
            throw Error("inference_failed", "The detector returned an unexpected shape");
        }
        const cv::Mat probability(resized.rows, resized.cols, CV_32FC1, output.data.data());
        return extract_boxes(probability, image.cols, image.rows, options);
    }

    // Per crop: does the text lie upside down?
    static std::vector<bool> classify(const Predictor& classifier, const std::vector<cv::Mat>& crops) {
        constexpr int width = 160, height = 80;
        std::vector<float> input(crops.size() * 3 * width * height);
        for (std::size_t i = 0; i < crops.size(); ++i) {
            cv::Mat resized;
            cv::resize(crops[i], resized, {width, height});
            to_chw(resized, imagenet_mean, imagenet_deviation, input.data() + i * 3 * width * height, width);
        }
        const Tensor output = infer(classifier, {int(crops.size()), 3, height, width}, input);
        if (output.shape != std::vector<int>{int(crops.size()), 2}) {
            throw Error("inference_failed", "The orientation classifier returned an unexpected shape");
        }
        std::vector<bool> flipped;
        for (std::size_t i = 0; i < crops.size(); ++i) flipped.push_back(output.data[2 * i + 1] > output.data[2 * i]);
        return flipped;
    }

    void recognize(const cv::Mat& image, const std::vector<Candidate>& candidates, const OcrOptions& options,
                   std::vector<TextLine>& lines) {
        std::vector<std::size_t> order(candidates.size());
        std::iota(order.begin(), order.end(), std::size_t(0));
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            return candidates[a].ratio() < candidates[b].ratio();
        });
        const auto width_of = [&](std::size_t index) {
            const double width = std::ceil(double(text_height) * candidates[index].ratio());
            return int(std::clamp(width, double(base_text_width), double(max_text_width)));
        };
        std::vector<std::vector<std::size_t>> batches;
        for (std::size_t start = 0; start < order.size();) {
            // Sorted by ratio, so the last member is always the widest.
            std::size_t end = start + 1;
            while (end < order.size() && end - start < std::size_t(options.rec_batch_size) &&
                   std::int64_t(end - start + 1) * width_of(order[end]) <= max_batch_width) {
                ++end;
            }
            batches.emplace_back(order.begin() + start, order.begin() + end);
            start = end;
        }
        std::vector<std::optional<TextLine>> recognized(candidates.size());
        std::atomic<std::size_t> remaining{batches.size()};
        std::exception_ptr failure;
        std::mutex mutex;
        const auto work = [&](std::size_t worker) {
            try {
                for (;;) {
                    // Widest first, so no long batch is left for the end.
                    std::size_t left = remaining.load();
                    do {
                        if (left == 0) return;
                    } while (!remaining.compare_exchange_weak(left, left - 1));
                    const auto& batch = batches[left - 1];
                    recognize_batch(worker, image, candidates, batch, width_of(batch.back()), options, recognized);
                }
            } catch (...) {
                const std::lock_guard<std::mutex> lock(mutex);
                if (!failure) failure = std::current_exception();
                remaining = 0;
            }
        };
        std::vector<std::thread> threads;
        for (std::size_t i = 1; i < std::min(recognizers_.size(), batches.size()); ++i) threads.emplace_back(work, i);
        work(0);
        for (auto& thread : threads) thread.join();
        if (failure) std::rethrow_exception(failure);
        for (auto& line : recognized) {
            if (line) lines.push_back(std::move(*line));
        }
    }

    void recognize_batch(std::size_t worker, const cv::Mat& image, const std::vector<Candidate>& candidates,
                         const std::vector<std::size_t>& batch, int width, const OcrOptions& options,
                         std::vector<std::optional<TextLine>>& recognized) {
        std::vector<cv::Mat> crops;
        for (const auto index : batch) crops.push_back(crop(image, candidates[index]));
        std::vector<bool> flipped;
        if (options.orientation) {
            flipped = classify(classifiers_[worker], crops);
            for (std::size_t i = 0; i < crops.size(); ++i) {
                if (flipped[i]) cv::rotate(crops[i], crops[i], cv::ROTATE_180);
            }
        }
        const std::size_t size = std::size_t(3) * text_height * width;
        std::vector<float> input(batch.size() * size, 0.0f);
        for (std::size_t i = 0; i < crops.size(); ++i) {
            const double natural = std::ceil(text_height * double(crops[i].cols) / crops[i].rows);
            cv::Mat resized;
            cv::resize(crops[i], resized, {std::clamp(int(std::min(natural, double(width))), 1, width), text_height});
            to_chw(resized, half, half, input.data() + i * size, width);
        }
        const Tensor output = infer(recognizers_[worker], {int(batch.size()), 3, text_height, width}, input);
        if (output.shape.size() != 3 || output.shape[0] != int(batch.size()) ||
            output.shape[2] != int(dictionary_.size())) {
            throw Error("inference_failed", "The recognizer does not match its dictionary");
        }
        const int steps = output.shape[1], classes = output.shape[2];
        for (std::size_t i = 0; i < batch.size(); ++i) {
            // Greedy CTC: drop blanks and repeats, average the kept probabilities.
            std::string text;
            float total = 0;
            int count = 0, previous = 0;
            for (int t = 0; t < steps; ++t) {
                const float* row = output.data.data() + (i * steps + t) * std::size_t(classes);
                const int best = int(std::max_element(row, row + classes) - row);
                if (best != 0 && best != previous) text += dictionary_[best], total += row[best], ++count;
                previous = best;
            }
            const float score = count ? total / count : 0;
            if (text.find_first_not_of(' ') == std::string::npos || score < options.rec_score_thresh) continue;
            const Candidate& c = candidates[batch[i]];
            TextLine line{text, score, c.det_score, {}, c.box};
            if (options.orientation) line.angle = flipped[i] ? 180 : 0;
            recognized[batch[i]] = std::move(line);
        }
    }

    ModelTier tier_;
    std::filesystem::path orientation_path_;
    int threads_;
    std::vector<std::string> dictionary_;
    Predictor detector_;
    std::vector<Predictor> recognizers_, classifiers_;
};

}  // namespace

std::unique_ptr<OcrEngine> make_engine(const ModelTier& tier, const OrientationModel& orientation, int threads) {
    return std::make_unique<PaddleEngine>(tier, orientation, threads);
}

bool inference_available() { return true; }

int resolve_threads(int requested) { return requested > 0 ? requested : std::min(performance_cores(), 6); }

Json engine_description() {
    return {{"runtime", "Paddle Inference"},
            {"version", PADDLE_OCR_PADDLE_VERSION},
            {"device", "cpu"},
            {"precision", "fp32"},
            {"linkage", "static"}};
}

}  // namespace paddle_ocr
