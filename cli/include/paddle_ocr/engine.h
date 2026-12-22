// The narrow boundary to OpenCV and Paddle Inference. No header above this one
// mentions either library.
#pragma once

#include "paddle_ocr/model_registry.h"
#include "paddle_ocr/types.h"

#include <memory>
#include <string_view>

namespace cv {
class Mat;
}

namespace paddle_ocr {

// A decoded 8-bit BGR image, upright after EXIF orientation.
struct Image {
    int width = 0;
    int height = 0;
    std::shared_ptr<const cv::Mat> pixels;
};

// Throws decode_failed. Dimensions are checked before pixels are allocated.
Image decode_image(std::string_view bytes);

class OcrEngine {
public:
    virtual ~OcrEngine() = default;
    // Loads what the task needs. Idempotent; run() calls it on demand.
    virtual void load(Task task, bool orientation) = 0;
    // Lines are returned in detector order; see reading_order.h.
    virtual OcrResult run(const Image& image, Task task, const OcrOptions& options) = 0;
};

// threads == 0 selects a laptop-oriented default.
std::unique_ptr<OcrEngine> make_engine(const ModelTier& tier, const OrientationModel& orientation, int threads);

bool inference_available();
int resolve_threads(int requested);
Json engine_description();

}  // namespace paddle_ocr
