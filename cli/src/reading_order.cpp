// Reading order, v1.
//
// 1. A page whose lines are mostly upside down is ordered as if rotated 180.
// 2. If a vertical gutter separates two columns of prose, the page is cut into
//    bands by the lines that cross the gutter (titles, footers); inside a band
//    the left column is read before the right one, recursively.
// 3. Otherwise lines are grouped into rows by vertical overlap, rows run top to
//    bottom, and lines within a row run left to right.
//
// A receipt or table also has a gutter ("item ....... price"). It must be read
// across, so a column only qualifies when its typical line is long relative to
// its height; short values such as prices keep the row order.
#include "paddle_ocr/reading_order.h"

#include <algorithm>
#include <numeric>

namespace paddle_ocr {
namespace {

struct Region {
    std::size_t index;
    float left, right, top, bottom;
    float height() const { return bottom - top; }
    float middle() const { return (top + bottom) / 2; }
};
using Regions = std::vector<Region>;
using Rows = std::vector<std::vector<std::size_t>>;

constexpr std::size_t min_column_lines = 3;
constexpr float min_column_aspect = 6.0f;

float median(std::vector<float> values) {
    if (values.empty()) return 0;
    std::nth_element(values.begin(), values.begin() + values.size() / 2, values.end());
    return values[values.size() / 2];
}

bool by_position(const Region& a, const Region& b) {
    if (a.middle() != b.middle()) return a.middle() < b.middle();
    if (a.left != b.left) return a.left < b.left;
    return a.index < b.index;
}

void emit_rows(Regions regions, Rows& output) {
    std::sort(regions.begin(), regions.end(), by_position);
    std::vector<Regions> rows;
    for (const auto& region : regions) {
        bool joined = false;
        if (!rows.empty()) {
            // Compare with the row's last member so a slightly skewed row holds.
            const Region& last = rows.back().back();
            const float overlap = std::min(last.bottom, region.bottom) - std::max(last.top, region.top);
            joined = overlap > 0.5f * std::min(last.height(), region.height());
            // Horizontally overlapping lines are stacked, never on one row.
            for (const auto& other : rows.back()) {
                const float shared = std::min(other.right, region.right) - std::max(other.left, region.left);
                if (shared > 0.5f * std::min(other.right - other.left, region.right - region.left)) joined = false;
            }
        }
        if (joined) {
            rows.back().push_back(region);
        } else {
            rows.push_back({region});
        }
    }
    for (auto& row : rows) {
        std::sort(row.begin(), row.end(), [](const Region& a, const Region& b) {
            return a.left != b.left ? a.left < b.left : by_position(a, b);
        });
        std::vector<std::size_t> indices;
        for (const auto& region : row) indices.push_back(region.index);
        output.push_back(std::move(indices));
    }
}

bool prose_column(const Regions& regions) {
    if (regions.size() < min_column_lines) return false;
    std::vector<float> aspects;
    for (const auto& r : regions) aspects.push_back((r.right - r.left) / std::max(1.0f, r.height()));
    return median(aspects) >= min_column_aspect;
}

struct Split {
    Regions left, right, crossing;
};

Split split_at(const Regions& regions, float x) {
    Split split;
    for (const auto& r : regions) (r.right <= x ? split.left : r.left >= x ? split.right : split.crossing).push_back(r);
    return split;
}

bool find_gutter(const Regions& regions, float& gutter) {
    if (regions.size() < 2 * min_column_lines) return false;
    std::vector<float> heights, lefts;
    for (const auto& r : regions) heights.push_back(r.height()), lefts.push_back(r.left);
    const float line_height = median(heights);
    std::sort(lefts.begin(), lefts.end());
    std::size_t best = 0;
    for (const auto& r : regions) {
        const auto next = std::lower_bound(lefts.begin(), lefts.end(), r.right + line_height * 0.8f);
        if (next == lefts.end()) continue;
        const float x = (r.right + *next) / 2;
        const Split split = split_at(regions, x);
        const std::size_t size = std::min(split.left.size(), split.right.size());
        // A real gutter is crossed only by the occasional title or footer.
        if (size <= best || split.crossing.size() * 5 > regions.size()) continue;
        if (!prose_column(split.left) || !prose_column(split.right)) continue;
        best = size;
        gutter = x;
    }
    return best > 0;
}

void order(const Regions& regions, Rows& output) {
    float gutter = 0;
    if (!find_gutter(regions, gutter)) {
        emit_rows(regions, output);
        return;
    }
    Split split = split_at(regions, gutter);
    std::sort(split.crossing.begin(), split.crossing.end(), by_position);
    const auto band = [&](float top, float bottom) {
        Regions left, right;
        for (const auto& r : split.left) if (r.middle() >= top && r.middle() < bottom) left.push_back(r);
        for (const auto& r : split.right) if (r.middle() >= top && r.middle() < bottom) right.push_back(r);
        order(left, output);
        order(right, output);
    };
    float top = -1e30f;
    for (std::size_t i = 0; i < split.crossing.size(); ++i) {
        band(top, split.crossing[i].middle());
        top = split.crossing[i].middle();
        // Consecutive crossing lines with nothing between them simply follow on.
        emit_rows({split.crossing[i]}, output);
    }
    band(top, 1e30f);
}

}  // namespace

std::vector<std::vector<std::size_t>> reading_rows(const std::vector<TextLine>& lines, int width, int height) {
    std::size_t flipped = 0;
    for (const auto& line : lines) flipped += line.angle.value_or(0) == 180;
    const bool upside_down = flipped * 2 > lines.size();
    Regions regions;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        Region region{i, 1e30f, -1e30f, 1e30f, -1e30f};
        for (Point p : lines[i].box) {
            if (upside_down) p = {float(width) - p.x, float(height) - p.y};
            region.left = std::min(region.left, p.x), region.right = std::max(region.right, p.x);
            region.top = std::min(region.top, p.y), region.bottom = std::max(region.bottom, p.y);
        }
        regions.push_back(region);
    }
    Rows rows;
    order(regions, rows);
    return rows;
}

void assemble(OcrResult& result) {
    std::vector<TextLine> ordered;
    result.text.clear();
    for (const auto& row : reading_rows(result.lines, result.width, result.height)) {
        if (!ordered.empty()) result.text += '\n';
        for (std::size_t i = 0; i < row.size(); ++i) {
            if (i) result.text += ' ';
            result.text += result.lines[row[i]].text;
            ordered.push_back(result.lines[row[i]]);
        }
    }
    result.lines = std::move(ordered);
}

}  // namespace paddle_ocr
