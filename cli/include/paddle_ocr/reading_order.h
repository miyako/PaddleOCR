// Deterministic geometric reading order. See docs in reading_order.cpp.
#pragma once

#include "paddle_ocr/types.h"

#include <vector>

namespace paddle_ocr {

// Rows of indices into `lines`, in reading order.
std::vector<std::vector<std::size_t>> reading_rows(const std::vector<TextLine>& lines, int width, int height);

// Reorders result.lines and assembles result.text: rows are separated by LF and
// lines sharing a row by one space. Recognized text itself is never rewritten.
void assemble(OcrResult& result);

}  // namespace paddle_ocr
