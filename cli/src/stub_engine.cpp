// Built with PADDLE_OCR_INFERENCE=OFF: targets for which no static Paddle
// Inference is shipped. The executable identifies itself and refuses to OCR.
#include "paddle_ocr/engine.h"
#include "paddle_ocr/platform.h"

namespace paddle_ocr {
namespace {
[[noreturn]] void unsupported() {
    throw Error("unsupported_target", "OCR inference is not available for this platform",
                {{"target", target_name()}});
}
}  // namespace

Image decode_image(std::string_view) { unsupported(); }
std::unique_ptr<OcrEngine> make_engine(const ModelTier&, const OrientationModel&, int) { unsupported(); }
bool inference_available() { return false; }
int resolve_threads(int) { return 0; }
Json engine_description() { return nullptr; }

}  // namespace paddle_ocr
