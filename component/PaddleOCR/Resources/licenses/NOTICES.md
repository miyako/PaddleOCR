# Third-party notices

`paddle-ocr` links the following libraries statically. Each license text is in
this folder. This project's own MIT license is in `LICENSE`.

| Component | License | Source |
| --- | --- | --- |
| Paddle Inference 3.4.0 | Apache-2.0 | https://github.com/PaddlePaddle/Paddle at `9ec620dd44571852155d520574fb32ee04c4ec8d` |
| PaddleOCR (text detection code) 3.8.0 | Apache-2.0 | https://github.com/PaddlePaddle/PaddleOCR at `5cf92330404ea5860077b488557bdce2268e980e` |
| OpenCV 4.13.0 | Apache-2.0 | https://github.com/opencv/opencv at `fe38fc608f6acb8b68953438a62305d8318f4fcd` |
| nlohmann/json 3.12.0 | MIT | https://github.com/nlohmann/json at `55f93686c01528224f448c19128836e7df245f72` |
| Clipper 6.4.2 | BSL-1.0 | https://sourceforge.net/projects/polyclipping/files/clipper_ver6.4.2.zip |

Paddle Inference contains Eigen (MPL-2.0; some files BSD, Apache-2.0 or
MINPACK), protobuf, glog, gflags, yaml-cpp, utf8proc, xxHash, zlib, libuv,
SLEEF, PocketFFT and DLPack; on Windows also oneDNN, Xbyak and OpenBLAS. They are
unmodified submodules of the Paddle revision above, where the source code of the
MPL-2.0 files is available.

OpenCV contains libjpeg-turbo, libpng, libtiff, libwebp and zlib. This software
is based in part on the work of the Independent JPEG Group.

## Models

PP-OCRv6 and PP-LCNet by the PaddlePaddle authors, Apache-2.0
(`PaddleOCR-LICENSE`), unmodified:

- https://huggingface.co/PaddlePaddle/PP-OCRv6_tiny_det at `d3177d4e5551463292a61e27cfca2b53e7c3fe9d`
- https://huggingface.co/PaddlePaddle/PP-OCRv6_tiny_rec at `0736086f72f666350ebcdc0c3a504eeac89cdfad`
- https://huggingface.co/PaddlePaddle/PP-OCRv6_small_det at `106c97591b235f607453300d9fc8c1cad1b25488`
- https://huggingface.co/PaddlePaddle/PP-OCRv6_small_rec at `bd619643acac4b9650c040234da8d944476ee3f1`
- https://huggingface.co/PaddlePaddle/PP-OCRv6_medium_det at `8e0f56fb2ef86b461d99cfc7ac5c137738985f61`
- https://huggingface.co/PaddlePaddle/PP-OCRv6_medium_rec at `e5a92bcbc5cc1b494628e458d267778f0704fd7c`
- https://huggingface.co/PaddlePaddle/PP-LCNet_x1_0_textline_ori at `cd237a44b0e359d4fe38310a416203cf7403faa5`
