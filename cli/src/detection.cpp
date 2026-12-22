// Ported from PaddleOCR v3.8.0 deploy/cpp_infer (Apache-2.0),
// Copyright (c) 2025 PaddlePaddle Authors; modified for paddle-ocr.
#include "detection.h"

#include <clipper.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>

namespace paddle_ocr {
namespace {

constexpr std::size_t max_candidates = 1000;

using Quad = std::array<cv::Point2f, 4>;

// Corners clockwise from the top-left, plus the shorter side.
Quad ordered_corners(const cv::RotatedRect& rectangle, float& shorter) {
    shorter = std::min(rectangle.size.width, rectangle.size.height);
    Quad points;
    rectangle.points(points.data());
    std::sort(points.begin(), points.end(), [](const auto& a, const auto& b) { return a.x < b.x; });
    if (points[0].y > points[1].y) std::swap(points[0], points[1]);
    if (points[2].y > points[3].y) std::swap(points[2], points[3]);
    return {points[0], points[2], points[3], points[1]};
}

float mean_probability(const cv::Mat& probability, const Quad& quad) {
    float left = quad[0].x, right = left, top = quad[0].y, bottom = top;
    for (const auto& p : quad) {
        left = std::min(left, p.x), right = std::max(right, p.x);
        top = std::min(top, p.y), bottom = std::max(bottom, p.y);
    }
    const auto clamp = [](float value, int limit) { return std::clamp(int(value), 0, limit - 1); };
    const int x0 = clamp(std::floor(left), probability.cols), x1 = clamp(std::ceil(right), probability.cols);
    const int y0 = clamp(std::floor(top), probability.rows), y1 = clamp(std::ceil(bottom), probability.rows);
    cv::Mat mask = cv::Mat::zeros(y1 - y0 + 1, x1 - x0 + 1, CV_8UC1);
    std::vector<cv::Point> polygon;
    for (const auto& p : quad) polygon.emplace_back(int(p.x) - x0, int(p.y) - y0);
    cv::fillPoly(mask, std::vector<std::vector<cv::Point>>{polygon}, cv::Scalar(1));
    return float(cv::mean(probability(cv::Rect(x0, y0, x1 - x0 + 1, y1 - y0 + 1)), mask)[0]);
}

// Grows the shrunken text kernel back to the full glyph height.
std::vector<cv::Point2f> unclip(const Quad& quad, float ratio) {
    double area = 0, length = 0;
    ClipperLib::Path path;
    for (int i = 0; i < 4; ++i) {
        const auto &a = quad[i], &b = quad[(i + 1) % 4];
        area += double(a.x) * b.y - double(a.y) * b.x;
        length += std::hypot(a.x - b.x, a.y - b.y);
        path.emplace_back(ClipperLib::cInt(a.x), ClipperLib::cInt(a.y));
    }
    if (length <= 0) return {};
    ClipperLib::ClipperOffset offset;
    offset.AddPath(path, ClipperLib::jtRound, ClipperLib::etClosedPolygon);
    ClipperLib::Paths solution;
    offset.Execute(solution, std::abs(area / 2) * ratio / length);
    std::vector<cv::Point2f> points;
    if (solution.size() == 1) {
        for (const auto& p : solution[0]) points.emplace_back(float(p.X), float(p.Y));
    }
    return points;
}

}  // namespace

cv::Size detector_size(int width, int height, int limit_side) {
    const double scale = std::min(1.0, double(limit_side) / std::max(width, height));
    const auto side = [&](int value) { return std::max(32, int(std::lround(value * scale / 32.0)) * 32); };
    return {side(width), side(height)};
}

std::vector<Detection> extract_boxes(const cv::Mat& probability, int width, int height, const OcrOptions& options) {
    cv::Mat mask;
    cv::threshold(probability, mask, options.det_thresh, 255, cv::THRESH_BINARY);
    mask.convertTo(mask, CV_8UC1);
    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(mask, contours, cv::RETR_LIST, cv::CHAIN_APPROX_SIMPLE);
    if (contours.size() > max_candidates) contours.resize(max_candidates);

    const float scale_x = float(width) / probability.cols, scale_y = float(height) / probability.rows;
    std::vector<Detection> result;
    for (const auto& contour : contours) {
        if (contour.size() <= 2) continue;
        float shorter = 0;
        const Quad kernel = ordered_corners(cv::minAreaRect(contour), shorter);
        if (shorter < 3) continue;
        const float score = mean_probability(probability, kernel);
        if (score < options.det_box_thresh) continue;
        const auto grown = unclip(kernel, options.det_unclip_ratio);
        if (grown.empty()) continue;
        const Quad quad = ordered_corners(cv::minAreaRect(grown), shorter);
        if (shorter < 5) continue;
        Detection detection;
        detection.score = score;
        for (int i = 0; i < 4; ++i) {
            detection.box[i] = {std::clamp(std::round(quad[i].x * scale_x), 0.0f, float(width - 1)),
                                std::clamp(std::round(quad[i].y * scale_y), 0.0f, float(height - 1))};
        }
        const Box& b = detection.box;
        if (std::hypot(b[0].x - b[1].x, b[0].y - b[1].y) < 4 || std::hypot(b[0].x - b[3].x, b[0].y - b[3].y) < 4) continue;
        result.push_back(detection);
    }
    return result;
}

}  // namespace paddle_ocr
