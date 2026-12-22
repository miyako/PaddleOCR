// Differentiable-binarization post-processing: probability map to text boxes.
#pragma once

#include "paddle_ocr/types.h"

#include <opencv2/core.hpp>

#include <vector>

namespace paddle_ocr {

struct Detection {
    Box box{};
    float score = 0;
};

// Side lengths fed to the detector: downscaled to the limit, multiples of 32.
cv::Size detector_size(int width, int height, int limit_side);

std::vector<Detection> extract_boxes(const cv::Mat& probability, int width, int height, const OcrOptions& options);

}  // namespace paddle_ocr
