# paddleocr-4d — Design and Implementation Specification

**Status:** 0.1.0 released for macOS arm64 and Windows x64; 4D itself is tested on macOS arm64 only (see §14)  
**Specification version:** 0.3.0  
**Protocol version:** 1  
**Component type:** CLI-backed 4D component (not a native 4D plug-in)  
**Native implementation:** C++17  
**Inference:** PaddlePaddle Inference + PP-OCRv6, CPU-only  
**Primary targets:** macOS arm64 and Windows x64  
**Default model:** PP-OCRv6 small

This document consolidates the strongest architectural, implementation, and testing proposals in the supplied design drafts. Requirements that depended on unverified PaddlePaddle or 4D behavior are marked **VERIFY**; §14 records what was found for each.

---

## 1. Product and design goals

`paddleocr-4d` provides offline, multilingual OCR to 4D applications and to command-line users. It wraps the PaddleOCR C++ inference pipeline in a native executable and exposes that executable through a thin 4D component.

The product has three deliberately separate layers:

1. **4D component** — a small, idiomatic 4D API for files, Blobs, Pictures, synchronous calls, queued asynchronous calls, and lifecycle management.
2. **Native CLI** — a standalone executable with a versioned UTF-8 JSON/JSONL protocol. It is independently usable and does not depend on 4D.
3. **Inference implementation** — PaddlePaddle Inference, the PP-OCRv6 detection and recognition models, image decoding, preprocessing, postprocessing, and result normalization.

The 4D component MUST NOT contain OCR inference logic. The CLI MUST NOT require a 4D runtime.

### 1.1 Goals

- No Python interpreter, Python package, or Python runtime dependency in the shipped product.
- C++ implementation using the full PaddlePaddle Inference runtime and the PaddleOCR C++ inference path.
- Static native linkage wherever supported and verified; no runtime download or package-manager installation.
- Offline operation: no network access, telemetry, model download, or update check.
- Multilingual printed-text OCR suitable for consumer laptops.
- Deterministic machine-readable output and stable error codes.
- Reuse one loaded model/predictor for repeated calls through a persistent worker.
- Keep the component thin and follow the packaging and process-management conventions of `miyako/4d-component-template` and `miyako/docling-4d`.

### 1.2 Non-goals for v1

- PDF rendering, office-document parsing, or document conversion. Inputs are raster images.
- Document layout analysis, table/formula/chart/seal recognition, or visual-language-model extraction.
- Document orientation classification, page unwarping, or handwriting-specific recognition.
- GPU, CUDA, DirectML, CoreML, or MPS inference.
- A network-facing HTTP service.
- Guaranteed reading order for vertical Japanese text.
- Runtime model downloads or automatic updates.
- A native 4D plug-in SDK implementation or a hybrid plug-in/component architecture.

### 1.3 Identity

| Item | Value |
|---|---|
| Repository / component / release archive | `PaddleOCR` (the GitHub repository name; the template requires them to be equal) |
| 4D namespace | `paddleocr` |
| Public class | `cs.paddleocr.OCR` |
| Native executable | `paddle-ocr` |
| Protocol | `1` |
| Default model tier | `small` |
| Device / precision | CPU / FP32 |
| Version tags | Prefix-free SemVer, e.g. `0.1.0` |

---

## 2. Supported platforms and linkage policy

The release target is consumer laptop hardware, not a generic server fleet.

| Platform | Intended release status | Architecture | Linkage requirement |
|---|---|---|---|
| macOS 13+ | Supported target | Apple Silicon arm64 | Paddle runtime and required native dependencies statically linked |
| Windows 10 1809+ | Supported target | x64, AVX2 baseline | Paddle runtime and required native dependencies statically linked |
| macOS x86_64 | No OCR | Intel | The universal binary has an Intel slice because the template requires one. It answers `--version` and `--capabilities`; everything else fails with `unsupported_target`, exit code 3 |
| Windows ARM64 | Not in initial release | ARM64 | No native artifact promised |
| Linux | Development/CI only | x86_64 | Not a release target |

**Static-linking is a release gate, not an assumption.** The supplied proposals identify platform-specific uncertainty: Paddle's Windows build may not emit a static inference library under its current build constraints, and macOS x86_64 support is uncertain. Phase 0 MUST prove the intended macOS arm64 and Windows x64 linkage from actual produced binaries. If Windows static linkage cannot be achieved with the pinned upstream revision, the project MUST stop and revise this requirement explicitly; it MUST NOT silently ship DLLs while describing the product as fully static.

The release binary MUST NOT depend on a separately installed PaddlePaddle, Python, OpenCV, or system package-manager runtime. Normal operating-system system libraries are permitted. The build report MUST include a dependency/linkage inspection for every release artifact.

The precise minimum macOS deployment target, Windows baseline, CPU instruction baseline, and signing/notarization requirements are **VERIFY** items (see §14).

---

## 3. Architecture

```text
4D application
  |
  +-- cs.paddleocr.OCR
        |
        +-- _CLI / _Process
        |     one-shot calls (diagnostics, verify, shell-compatible use)
        |
        +-- _Server
              |
              +-- 4D.SystemWorker
                    |
                    +-- paddle-ocr serve --protocol stdio
                          |
                          +-- request handler / JSONL framing
                          +-- OCR pipeline
                                +-- image decode and limits
                                +-- PP-OCRv6 detector
                                +-- crop / normalize / batch
                                +-- PP-OCRv6 recognizer
                                +-- reading-order assembly
                                +-- normalized result
```

The native executable is the product boundary. 4D launches it through `4D.SystemWorker`; no shell is involved. The component owns worker lifecycle, request queuing, and conversion between 4D types and the CLI protocol.

### 3.1 One-shot and persistent operation

- `ocr` performs one request and exits. It is useful for command-line use, diagnostics, and simple integrations.
- `serve --protocol stdio` loads the selected model once, creates the predictor once, and processes multiple requests until `shutdown` or EOF.
- The 4D component SHOULD use persistent `serve` mode for normal operation. This avoids paying model-load and predictor-creation costs for every image.
- Batch processing in the CLI is useful to shell users. The 4D `recognizeBatch` convenience method is implemented as queued requests to the same server, preserving per-file results and order.

The server is single-flight per instance in v1. Requests may be queued by the host, but inference is serialized within that server. Multiple component instances may run independently, subject to memory and CPU limits.

### 3.2 Transports

**v1 transport: JSONL over stdin/stdout.** This is the simplest portable process boundary, avoids local port allocation and authentication complexity, and works directly with `SystemWorker` message delivery.

Loopback HTTP was proposed as an alternative, but is deferred. A socket server expands the attack surface and is not needed by the 4D component. The protocol and request handler should remain transport-independent so HTTP can be added later without changing OCR semantics.

---

## 4. Model strategy

Use PP-OCRv6 detection and recognition inference models in Paddle Inference format. Model files are bundled with the component and selected through a versioned manifest.

| Tier | Intended use | Japanese | Policy |
|---|---|---:|---|
| `tiny` | Lowest resource use / speed | No, according to the supplied model proposal | Optional; never the multilingual default |
| `small` | Consumer laptop, multilingual default | Yes | Default |
| `medium` | Higher accuracy where latency and memory permit | Yes | Optional quality tier |

The supplied proposals describe `small` and `medium` as supporting 50 languages, including Japanese, Simplified/Traditional Chinese, and English; `tiny` supports 49 and lacks Japanese. The exact language coverage, dictionaries, and model revisions MUST be checked against the pinned model files before release. Do not infer that a model supports a language merely because the OCR pipeline accepts Unicode.

Korean, Arabic, Thai, Cyrillic, and other script-specific coverage MUST be treated as unverified unless the selected recognizer dictionary/model explicitly supports them. The CLI may support an explicit recognition-model override for development and advanced users, but the v1 4D API need not expose arbitrary model selection.

### 4.1 Packaging and integrity

Suggested layout:

```text
Resources/
  bin/
    macOS/paddle-ocr
    Windows/paddle-ocr.exe
  models/
    models.json
    PP-OCRv6_tiny/
      det/
      rec/
    PP-OCRv6_small/
      det/
      rec/
    PP-OCRv6_medium/
      det/
      rec/
  licenses/
  ...
```

`models.json` is the runtime model registry. It records model tier, relative detector and recognizer paths, language metadata, file inventory, sizes, and SHA-256 digests. The registry MUST be versioned and validated. Paths are resolved relative to the manifest directory, normalized, and constrained to remain inside the model root.

A separate `upstream.json` records pinned source revisions, model snapshot identifiers, download origins, license information, and build provenance. It is build/release metadata, not a runtime instruction source.

The component MUST NOT download models. Model verification is performed by `verify` and may be requested during diagnostics or release validation. Normal startup SHOULD avoid re-hashing every large model file on every request; the exact verification policy must balance integrity and startup time and be documented.

**Policy:** loading checks the registry, paths and file sizes. `verify` and `--capabilities --verify` also check every SHA-256.

---

## 5. Native CLI contract

Executable: `paddle-ocr` (`paddle-ocr.exe` on Windows).

All commands use UTF-8. Diagnostics and errors go to stderr; successful machine-readable output goes to stdout. stdout MUST contain no banners, progress bars, logging, or other non-protocol bytes.

### 5.1 Commands

```text
paddle-ocr --version
paddle-ocr --capabilities [--verify]
paddle-ocr ocr <image> [options]
paddle-ocr detect <image> [options]
paddle-ocr recognize <image> [options]
paddle-ocr serve --protocol stdio [options]
paddle-ocr verify [options]
paddle-ocr <directory> [--recursive] [batch options]
```

The exact positional/flag grammar is frozen by CLI contract tests before v1. Unknown flags, duplicate singleton flags, missing values, invalid enum values, and mutually exclusive arguments MUST fail deterministically.

### 5.2 Shared options

```text
--model <tiny|small|medium>       Default: small
--model-dir <path>                CLI-only model root override
--threads <n>                     0-64; 0 = automatic; default 0
--det-limit-side <n>              64-4000; default 1536
--det-thresh <float>              0-1; default 0.3
--det-box-thresh <float>          0-1; default 0.6
--det-unclip-ratio <float>        0.5-5; default 1.5
--rec-score-thresh <float>        0-1; default 0
--rec-batch-size <n>              1-64; default 1
--orientation / --no-orientation  Text-line orientation classifier; default on
--to <text|json|jsonl>
-o, --output <path>
--log-level <error|warn|info|debug>
```

These defaults come from measurements on an Apple M5 Pro. 1536 finds 7-point text on a 300 dpi A4 page; batches larger than 1 did not make the CPU path faster. An option without effect on a command (for example `--rec-batch-size` with `detect`) is an error. The model directory is a process-level CLI option only. A JSON request MUST NOT be able to redirect model loading.

`--threads 0` uses the number of performance cores, at most 6. Thread defaults MUST be benchmarked rather than assuming that all logical cores improve latency or responsiveness. oneDNN/MKLDNN is enabled only where the pinned build and platform tests prove it stable and beneficial.

### 5.3 Input forms

- A filesystem image path.
- `-` for image bytes on stdin in one-shot mode.
- A JSON request file via `--request <absolute-path>` for integrations requiring a structured request.
- In JSONL server mode, either a path or base64-encoded bytes may be supplied. The two forms are mutually exclusive.

Paths are local filesystem paths only. URL schemes are rejected. The CLI MUST handle spaces, quotes, backslashes, and non-ASCII path characters without shell interpretation.

### 5.4 Exit codes

| Exit | Meaning |
|---:|---|
| `0` | Success |
| `1` | Runtime failure: model, decode, inference, or I/O |
| `2` | Invalid arguments, invalid options, or malformed one-shot request |
| `3` | Unsupported platform/architecture |
| `10` | Partial batch failure |

Server-mode request errors are returned per request and do not normally terminate the server. Fatal initialization or protocol framing errors terminate the process with a non-zero exit.

### 5.5 Machine output

- `--to text`: plain recognized text.
- `--to json`: one JSON object.
- `--to jsonl`: one JSON object per input/result or progress event, as defined by the batch contract.
- `--output` writes the selected representation to a file; stdout behavior is explicitly defined and tested for each mode.
- Errors use a stable JSON object on stderr in one-shot mode. Human-readable messages are diagnostic; error codes and structured details are the compatibility contract.

---

## 6. JSON and JSONL protocol v1

The protocol is UTF-8, newline-delimited JSON (NDJSON). Every frame is one JSON object followed by LF. A frame MUST NOT contain a literal unescaped newline inside a JSON string. The maximum accepted frame size is 64 MiB; exceeding it is a fatal protocol error.

### 6.1 Error object

```json
{
  "protocol": 1,
  "id": 17,
  "ok": false,
  "error": {
    "code": "decode_failed",
    "message": "Image could not be decoded",
    "details": { "field": "input" }
  }
}
```

`id` is echoed from the request; it is `null` when the request cannot be parsed sufficiently to recover an id. `details` is optional and contains stable machine-readable fields. Human-readable `message` text may change.

### 6.2 Server handshake and control

The first server output MUST be a ready event:

```json
{"protocol":1,"event":"ready","model":"small","capabilities":{...}}
```

Control requests:

```json
{"protocol":1,"id":1,"method":"ping"}
{"protocol":1,"id":2,"method":"shutdown"}
```

Control responses:

```json
{"protocol":1,"id":1,"ok":true,"value":{"status":"ready","requests":0}}
{"protocol":1,"id":2,"ok":true,"value":{"status":"shutting_down"}}
```

EOF is a graceful shutdown request after any in-flight response has been written. `shutdown` is idempotent.

### 6.3 OCR request

```json
{
  "protocol": 1,
  "id": 3,
  "method": "ocr",
  "input": { "path": "/absolute/path/to/image.png" },
  "options": {
    "orientation": true,
    "detLimitSide": 960
  },
  "output": "json"
}
```

Alternative byte input:

```json
{
  "protocol": 1,
  "id": 4,
  "method": "ocr",
  "input": { "base64": "..." },
  "options": {},
  "output": "json"
}
```

Exactly one of `input.path` or `input.base64` MUST be present. Unknown top-level fields and unknown option fields are rejected. Model selection is fixed at server startup; requests cannot specify `modelDir` or another model root.

### 6.4 Success result

```json
{
  "protocol": 1,
  "id": 3,
  "ok": true,
  "value": {
    "width": 2480,
    "height": 3508,
    "text": "Recognized text",
    "lines": [
      {
        "text": "Recognized text",
        "score": 0.98,
        "detScore": 0.94,
        "angle": 0,
        "box": [[100, 120], [800, 120], [800, 180], [100, 180]]
      }
    ],
    "elapsedMs": 412
  }
}
```

Coordinates are in the original decoded image coordinate space, after accounting for EXIF orientation. Boxes are quadrilaterals in clockwise order. `score` is recognition confidence; `detScore` is detector confidence when available. If upstream does not expose a field, it MUST be omitted or explicitly null according to the frozen schema—never fabricated.

The exact schema, numeric precision, nullability, and ordering are locked by schema and golden tests.

### 6.5 Reading order

The initial policy is a deterministic geometric ordering:

1. Normalize box coordinates to the oriented image coordinate system.
2. Group text lines into rows using vertical overlap/center-distance heuristics.
3. Sort rows top-to-bottom.
4. Sort lines within a row left-to-right.
5. Preserve each recognized line's original text; do not insert spaces into the line itself.

Two-column pages require a documented rule and synthetic tests. The v1 rule should favor a stable column-aware order over arbitrary global y/x sorting. Mixed CJK/ASCII spacing is not rewritten by the assembler. Vertical Japanese text may be detected and recognized line-by-line, but complete tategaki reading order is not guaranteed in v1.

### 6.6 Image decoding and resource limits

Decode through the pinned OpenCV path. Apply EXIF orientation consistently before detection and return dimensions/boxes in the resulting oriented coordinate space.

Initial safety limits (final values calibrated in Phase 0/1):

- Maximum encoded input size: 64 MiB.
- Maximum decoded pixel count: 100 megapixels.
- Reject zero dimensions, unsupported formats, truncated/corrupt images, and dimensions that overflow internal arithmetic.
- Check headers and dimensions before allocating full decoded buffers where possible.
- Bound recognition batch size and intermediate crop memory.
- Avoid unbounded accumulation of request frames, logs, and result buffers.

The server MUST remain alive after a recoverable per-request error.

---

## 7. C++ implementation

Use C++17 and CMake. Keep Paddle-specific code behind a narrow adapter so that the protocol, model registry, and result schema do not depend on Paddle headers.

Suggested source layout:

```text
native/
  CMakeLists.txt
  cmake/
  include/paddle_ocr/
    types.h
    options.h
    model_registry.h
    image_decoder.h
    pipeline.h
    request_handler.h
    server.h
  src/
    main.cpp
    cli/
      arguments.cpp
      commands.cpp
    protocol/
      jsonl_reader.cpp
      json_writer.cpp
    models/
      model_registry.cpp
      manifest.cpp
    image/
      image_decoder.cpp
      image_limits.cpp
    pipeline/
      paddle_adapter.cpp
      detector.cpp
      recognizer.cpp
      reading_order.cpp
      result.cpp
    server/
      stdio_server.cpp
      request_handler.cpp
  tests/
```

### 7.1 Core interfaces

Keep public internal types value-oriented and independent of Paddle:

```cpp
struct Point {
    float x;
    float y;
};

struct TextLine {
    std::string text;              // UTF-8
    float score;
    std::optional<float> det_score;
    std::optional<int> angle;
    std::array<Point, 4> box;
};

struct OcrResult {
    int width;
    int height;
    std::string text;
    std::vector<TextLine> lines;
    std::int64_t elapsed_ms;
};

class OcrEngine {
public:
    virtual ~OcrEngine() = default;
    virtual OcrResult recognize(const Image& image,
                                const OcrOptions& options) = 0;
};
```

The actual `Image` type should be an internal decoded-image abstraction or a narrowly scoped OpenCV matrix wrapper. Do not expose `cv::Mat` in public protocol or component-facing headers.

### 7.2 Pipeline responsibilities

- Decode and orient the image.
- Validate resource limits.
- Run text detection.
- Sort/normalize detected regions.
- Crop and preprocess text regions.
- Batch recognition.
- Apply orientation handling if enabled and available.
- Assemble reading order and normalized UTF-8 output.
- Return stable geometry and confidence metadata.

PaddleOCR's C++ inference example is an integration reference, not an API contract. The adapter MUST be written against a pinned PaddleOCR/PaddlePaddle revision and isolate upstream naming/structure changes.

### 7.3 Runtime behavior

- Load detector and recognizer once per server process.
- Warm up only if measurements show a repeatable benefit; verify that warmup does not poison oneDNN shape caches or materially increase startup.
- Keep inference serialized per server in v1.
- Reuse allocated buffers where safe, but cap retained memory.
- Emit all logs to stderr.
- Do not let Paddle/GLOG output contaminate stdout.
- Treat inference exceptions as request errors where safe; fatal runtime corruption terminates the server.

---

## 8. Build system and dependency policy

CMake builds the standalone executable. Build scripts pin all dependencies and model artifacts; builds MUST be reproducible from recorded revisions and hashes.

### 8.1 Dependencies

- Pinned PaddlePaddle Inference runtime, built from source where required for static linkage.
- Pinned PaddleOCR C++ inference implementation or a minimal maintained adapter to its supported C++ entry points.
- Minimal OpenCV build containing only required image codecs and image operations.
- A small JSON library such as `nlohmann/json`.
- Optional platform math/acceleration dependencies only when their linkage and redistribution are verified.

Avoid pulling the full OpenCV distribution or unrelated Paddle operators into the consumer binary. Enable only the operators and kernels required by the selected PP-OCRv6 detection/recognition pipeline.

### 8.2 Static-link requirements

- Static C/C++ runtime policy must be consistent across dependencies.
- Windows uses `/MT` if every linked archive is compatible; mixed CRT linkage is not acceptable without an explicit, tested exception.
- macOS links required Paddle/OpenCV archives and system frameworks; inspect the final executable with platform tools.
- Ensure static registration of required Paddle operators/kernels is retained by the linker (whole-archive or explicit registration as required). A successful link alone is insufficient: a test binary MUST execute a detector and recognizer forward pass.
- Record binary size, archive inventory, link map, and dependency inspection output.

### 8.3 Build artifacts and pins

`upstream.json` MUST pin:
- PaddlePaddle source revision and build options;
- PaddleOCR source revision;
- OpenCV revision and enabled modules/codecs;
- JSON library revision;
- model snapshot/revision and checksums;
- compiler, CMake, and relevant SDK versions.

Do not use floating branches or unversioned downloads in release builds. Dependency artifacts cached by CI MUST be keyed by platform, architecture, compiler/toolchain, build flags, and upstream revision.

---

## 9. 4D component API

Public class: `cs.paddleocr.OCR`.

The component is a facade over a long-lived `_Server` controller and the shared `_CLI`/`_Process` helpers. Follow the conventions of `miyako/4d-component-template` and reuse the established process/error-capture patterns from `docling-4d` where applicable; do not fork or casually modify helper contracts.

### 9.1 Constructor

```4d
$ocr:=cs.paddleocr.OCR.new()
$ocr:=cs.paddleocr.OCR.new("small")
$ocr:=cs.paddleocr.OCR.new("medium"; $options)
```

Constructor options include model tier, thread count, and default OCR options. Model selection is fixed for the lifetime of a server instance. Invalid constructor values produce a documented error result or exception consistently; choose and test one behavior before implementation.

**Decision:** the constructor never fails. Every method of an invalidly constructed instance returns `invalid_options`.

### 9.2 Synchronous methods

```4d
$result:=$ocr.recognizeFile($file; $options)
$result:=$ocr.recognizeBlob($blob; "scan.png"; $options)
$result:=$ocr.recognizePicture($picture; $options)
$result:=$ocr.detectFile($file; $options)
$result:=$ocr.recognizeBatch($files; $options)
$result:=$ocr.recognizeLine($file; $options)
```

The component also offers `status()`, `version()`, `capabilities()` and `terminateAll()`, which a fresh instance can call from `On Exit`. The class reference is `component/PaddleOCR/Documentation/Classes/OCR.md`.

Return shape:

```4d
// Success
{ok: True; value: {text: "..."; lines: [...] ; width: 0; height: 0}}

// Failure
{ok: False; error: {code: "decode_failed"; message: "..."; details: {}}}
```

- `recognizeFile` sends the file's platform path; it does not copy the file.
- `recognizeBlob` writes the Blob to a temporary file under a per-instance component cache folder and sends the path. This avoids base64 expansion and giant Text values. The temporary file is deleted after completion, failure, timeout, or termination.
- `recognizePicture` converts the Picture to PNG Blob and follows the Blob path. Null/empty pictures return `invalid_options`.
- The component does not expose arbitrary model-directory overrides.
- Synchronous calls block the calling process until response or timeout. Samples MUST demonstrate worker usage and MUST NOT recommend blocking the main UI event loop.
- Calls on one instance are FIFO and single-flight.

### 9.3 Asynchronous methods

```4d
$job:=$ocr.recognizeAsync($file; $options; Formula(onDone($1)))
$job:=$ocr.recognizeBlobAsync($blob; "scan.png"; $options; Formula(onDone($1)))
$cancelled:=$ocr.cancel($job.jobId)
$ocr.terminate()
```

A queued job returns `{jobId: Text; ok: True}`. Invalid arguments or a job that cannot be queued return an error immediately; the callback is not called in that case.

The callback is invoked exactly once with the synchronous result shape plus `jobId`. Queue processing MUST comply with 4D `SystemWorker` callback/process rules; if callbacks require a `CALL WORKER` process for the selected 4D version, the component MUST arrange for that worker explicitly.

`cancel(jobId)` returns True only when a queued job is removed; its callback then fires once with `cancelled`. It returns False for an unknown or already-running job. In-flight inference is not interrupted; `terminate()` stops the worker and cancels all pending/in-flight jobs.

### 9.4 Server lifecycle

States:

```text
idle -> starting -> ready <-> busy -> terminating -> idle
                    \                    /
                     -> dead ------------
```

- Start lazily on first request.
- First server line MUST be `ready` and identify the expected model.
- Startup timeout: 30 seconds initially; calibrate on reference hardware.
- Send UTF-8 JSONL as Blob messages, including trailing LF.
- Accumulate stdout Blob chunks and split on byte `0x0A`; decode each complete line as UTF-8 only after framing. This supports arbitrary chunk boundaries, including splits within multibyte characters.
- Match each response id to the in-flight job. A malformed line, mismatched id, or unexpected process exit is a protocol/server failure.
- Capture stderr in a bounded ring buffer (64 KiB); include only the tail (up to 4 KiB) in diagnostic error details.
- `terminate()` is idempotent, sends `shutdown`, waits briefly, then force-terminates if needed. It is safe before first use. After termination, the instance may be reused and lazily starts a new worker.

A timed-out inference cannot safely be interrupted in-process. The component terminates that server, returns `timeout` for the active job, and starts a fresh server for subsequent queued work. Do not automatically retry the failed active request.

### 9.5 Concurrency and memory

One server instance serializes requests. Separate instances may run concurrently, but each loads its own model and consumes additional memory. Documentation MUST make this cost clear. The component SHOULD expose a predictable lifecycle and encourage reuse of an instance rather than constructing one per image.

---

## 10. Error taxonomy

| Code | Meaning | Typical origin |
|---|---|---|
| `invalid_arguments` | CLI syntax or argument error | CLI |
| `invalid_options` | Invalid OCR option or component argument | CLI / 4D |
| `invalid_request` | Malformed JSON or unsupported protocol field | Protocol |
| `unsupported_target` | No binary for this platform/architecture | Component / CLI |
| `model_missing` | Manifest or model files missing/invalid | Model registry |
| `model_integrity_failed` | Model checksum mismatch | Model registry |
| `decode_failed` | Unsupported, corrupt, oversized, or unreadable image | Image decoder |
| `inference_failed` | Paddle or pipeline failure | Inference |
| `io_failed` | File or temporary-file operation failed | I/O |
| `timeout` | Host-side request timeout | 4D component |
| `cancelled` | Job cancelled before completion or by termination | 4D component |
| `server_died` | Worker exited or violated protocol | 4D component |
| `launch_failed` | Executable missing or could not be launched | 4D component |

CLI exit codes and component-side errors are related but not identical. The protocol error `code` is authoritative for a request; the process exit code describes process-level termination. Error messages are for diagnostics, not branching.

---

## 11. Security and operational constraints

- No network access, telemetry, analytics, update checks, or runtime downloads.
- The server listens to stdin/stdout only; no socket is opened in v1.
- Request JSON cannot change model paths, load arbitrary plugins, or alter process environment.
- Input paths are accessed with the same user permissions as the 4D host. The component does not elevate privileges.
- Resolve model paths and verify that manifest entries remain within the model root; reject path traversal and, where feasible, symlink escapes.
- Use unpredictable temporary filenames in a per-instance cache directory. Apply restrictive permissions where supported and clean up on all exit paths.
- Bound input size, decoded dimensions, JSONL frame size, result size, logs, and retained buffers.
- Do not invoke a shell. Quote executable and argument paths through the established `_Process` helper.
- Strip or ignore environment variables that can unexpectedly alter Paddle/GLOG behavior where the 4D API permits. The CLI's effective configuration MUST be explicit and flag/manifest driven.
- Avoid logging full image contents, OCR text, or sensitive file paths unless debug logging is explicitly enabled.

---

## 12. Acceptance tests

Tests are contract-first. The CLI schema, error codes, result geometry, and component method behavior are frozen through automated tests before release. Test drivers may use Python; the shipped application may not.

### 12.1 Phase 0 spike gate

Do not begin full component implementation until:
- a minimal static C++ executable builds on macOS arm64 and Windows x64;
- the executable loads the selected small detector and recognizer;
- a Japanese golden image produces the expected text;
- linkage inspection proves the intended static runtime policy;
- binary size, cold start, warm latency, and peak RSS are recorded;
- all Phase 0 verification items in §14 are answered or the spec is revised.

### 12.2 CLI contract tests

At minimum:

- `--version` and `--capabilities` exact schemas; no model load for `--version`.
- Unknown/duplicate flags and missing values return exit 2 with empty stdout.
- File input and stdin input produce equivalent results.
- Text, JSON, and JSONL output conform exactly to the documented schemas.
- Corrupt, truncated, unsupported, and oversized images return `decode_failed`.
- All bundled tiers load; tiny reports that Japanese is unsupported.
- Orientation-enabled and disabled behavior is covered with rotated fixtures.
- Batch order, output naming, collisions, partial failures, and abort-on-error are deterministic.
- Request-file parsing rejects unknown fields and model-path overrides.
- `detect` returns geometry; `recognize` handles a single-line crop.
- Paths containing spaces, quotes, backslashes, and Japanese characters work.
- Annotation output, if included in v1, is a valid image with original oriented dimensions.
- stdout contains only protocol output; all diagnostics remain on stderr.

### 12.3 JSONL server tests

- Ready event is first; ping, OCR, and shutdown work.
- EOF shuts down gracefully after in-flight work.
- Malformed JSON, unknown method, missing input, conflicting path/base64, and unknown options return per-request errors without killing the server.
- Path and base64 forms produce equivalent results.
- Pipelined requests preserve response ids and documented ordering.
- Repeated requests do not cause unbounded memory or file-descriptor growth.
- Oversized frames fail deterministically.
- Missing model prevents the ready event and exits with a structured diagnostic.
- Read/write chunk-boundary tests split frames at arbitrary byte positions, including within UTF-8 sequences.

### 12.4 C++ tests and golden corpus

Unit tests cover option validation, model registry resolution, manifest integrity, JSON round trips, image limits, EXIF orientation, reading-order assembly, and static operator registration.

The committed `tests/corpus/` MUST contain licensed, reproducible fixtures and expected outputs, including:
- Japanese printed receipt;
- English letter;
- Chinese sign;
- mixed Japanese/English page;
- 180-degree rotated page;
- low-contrast scan;
- blank image;
- single-line crop;
- EXIF-rotated JPEG.

Text assertions are exact for designated printed fixtures. Bounding-box comparison uses IoU >= 0.8 matched by line text; confidence tolerance is calibrated and documented. Golden updates require review and an explanation of the model/runtime change.

### 12.5 4D host tests

- Install the packaged component and resolve `cs.paddleocr.OCR`.
- Validate constructor and capability behavior.
- Compare file, Blob, and Picture OCR results.
- Verify sync results and async callback exactly-once behavior.
- Verify FIFO queue order, queued cancellation, and in-flight cancellation semantics.
- Force timeout and server death; ensure the active job fails and later queued work recovers through respawn.
- Verify idempotent termination and reuse after termination.
- Run from install paths containing spaces and Japanese characters.
- Run multiple instances without id cross-talk.
- Exercise large Japanese responses split across many `onData` chunks.
- Simulate unsupported target without attempting process launch.

### 12.6 Performance and packaging gates

Measured with the release build of the CLI on an Apple M5 Pro (macOS 27), 6 threads. Budgets are regression limits for that machine; Windows has none until it has been measured.

| Metric | Proposed | Measured | Budget |
|---|---:|---:|---:|
| Small server ready, files cached | <= 3 s | 0.24 s | <= 1 s |
| Warm small OCR, 2480x3508 page, 44 lines | <= 1.5 s | 1.6 s | <= 2.5 s |
| Warm medium OCR, same page | <= 4 s | 5.3 s | <= 7 s |
| Small peak RSS, same page | <= 1 GiB | 1.3 GB | <= 1.6 GB |
| Medium peak RSS, same page | <= 2 GiB | 3.9 GB | <= 4.5 GB |
| 20 images, server vs 20 launches | >= 3x | 1.5x | >= 1.3x |

The proposed figures assumed a slow model load; it takes a quarter of a second, so a persistent server saves less than expected. Peak memory follows the detection size: medium at `detLimitSide` 960 needs 1.8 GB. It does not grow over repeated requests.

Packaging tests verify template-compatible component layout, model and license inclusion, binary linkage, manifest/checksum verification, and deterministic archives from identical inputs.

---

## 13. Implementation plan

### Phase 0 — feasibility spike

1. Pin PaddlePaddle, PaddleOCR, OpenCV, and PP-OCRv6 model revisions.
2. Build a minimal C++17 executable with the intended static linkage on both release platforms.
3. Load PP-OCRv6 small detector and recognizer.
4. OCR the Japanese golden fixture and verify text, boxes, and UTF-8 output.
5. Inspect binary dependencies, operator registration, binary size, startup, latency, and RSS.
6. Record every verification result and update this document before proceeding.

### Phase 1 — native CLI

1. Implement model manifest and verification.
2. Implement image decoding, EXIF handling, limits, and pipeline adapter.
3. Implement normalized result types and deterministic reading order.
4. Implement `ocr`, `detect`, `recognize`, `--version`, `--capabilities`, and `verify`.
5. Freeze JSON schema, exit codes, and CLI contract tests.
6. Add JSONL stdio server and protocol tests.

### Phase 2 — 4D component

1. Establish repository and packaging structure from `4d-component-template`.
2. Implement facade and one-shot `_CLI` behavior.
3. Implement persistent `_Server` with robust Blob framing and stderr capture.
4. Add file, Blob, Picture, batch, async queue, cancellation, timeout, and termination.
5. Add host integration tests and examples.

### Phase 3 — release hardening

1. Complete platform signing/notarization and Windows signing as applicable.
2. Verify model and dependency licenses and notices.
3. Run the full acceptance suite on native release runners.
4. Produce deterministic archive, checksums, provenance, and per-platform test report.
5. Release only after packaged binaries pass linkage and real-host smoke tests.

CI should follow the template's small workflow surface (Build, Bump version, CI) where compatible. Platform jobs must build natively; a platform not tested is reported `not_run`, never implied to have passed.

---

## 14. Phase 0 verification checklist

Answers apply to the revisions in `cli/deps/upstream.json`. "arm64" means macOS on Apple silicon.

| ID | Status | Answer |
|---|---|---|
| V-1 | Answered | Paddle 3.4.0 loads all PP-OCRv6 tiers in the new IR format (`inference.json`). Build flags are in `cli/deps/build_sdk.py`; the archive inventory is written to `build/sdk/sdk.json`. |
| V-2 | Answered, arm64 | Yes. `otool -L` lists only Accelerate, libc++ and libSystem. The executable is 102 MB, after registering only the kernels OCR needs and stripping exports (168 MB before). |
| V-3 | Answered | Yes: `/MT`, with OpenBLAS and oneDNN as static libraries and no additional DLLs, checked by a test. oneDNN runs without OpenMP because MSVC provides that only as a DLL, and contains only the primitives in use. The signed executable is 131.5 MB; the signing service accepts up to 134.2 MB (128 MiB). |
| V-4 | Answered | The upstream C++ interface (`deploy/cpp_infer/src/api`) takes file paths only and returns objects that can print or save themselves, not result fields. The CLI calls Paddle Inference directly and contains its own pre- and postprocessing, with the detection part derived from PaddleOCR. |
| V-5 | Answered | The recognizer's `inference.yml` embeds its dictionary. Tiny: 49 languages, no kana. Small and medium: 50, including Japanese. None has Hangul, Cyrillic, Arabic or Thai. |
| V-6 | Partly | Minimum macOS 13.0, checked in the binary (`LC_BUILD_VERSION`). On Windows the CLI is tested on Windows Server 2022 only; the stated baseline, Windows 10 1809 with AVX2, is untested. |
| V-7 | Answered, arm64 | OpenCV applies EXIF orientation when decoding; `exif-rotated.jpg` covers it. |
| V-8 | Answered, arm64 | The first request costs about 5 % more than later ones, so there is no warmup. The oneDNN shape cache is limited to 10 entries; its effect is unmeasured. |
| V-9 | Answered, arm64 | None: all tiers run in a sandbox that denies file writes and network access. A registry path that leaves the model folder is refused with `model_missing`. |
| V-10 | Answered, arm64 | Yes: every tier runs detection and recognition in the release build's contract vectors and tests. |
| V-11 | Answered | The macOS executable runs under the hardened runtime without entitlements; 0.1.0 is signed with a Developer ID and notarized. The Windows executable is signed through `miyako/4d-windows-signing`, which accepts files up to 128 MiB. |
| V-12 | Answered | All of them, without rebuilding anything. Only the model and thread count are fixed per process. |

No implementation should silently ignore a documented option because the upstream API cannot apply it per request. Either implement it, reject it, or revise the contract with evidence.

---

## Appendix A. Example usage

### Shell

```sh
paddle-ocr --version
paddle-ocr --capabilities
paddle-ocr scan.png
paddle-ocr scan.png --model medium --to json -o scan.json
cat scan.png | paddle-ocr - --to json
paddle-ocr serve --protocol stdio --model small
```

### 4D

```4d
var $ocr : cs.paddleocr.OCR
var $result : Object

$ocr:=cs.paddleocr.OCR.new("small")
$result:=$ocr.recognizeFile(File("/RESOURCES/scan.png"))

If ($result.ok)
    // $result.value.text
    // $result.value.lines
Else
    // $result.error.code
End if

$ocr.terminate()
```

---

## Appendix B. Upstream option mapping

The CLI implements these steps itself (V-4); the names show the corresponding upstream parameter. All apply per request.

| Component/CLI option | Expected upstream parameter | Notes |
|---|---|---|
| Model tier | detector/recognizer model directory fields | Resolved by manifest |
| Orientation | text-line orientation model and enable flag | Bundled: PP-LCNet_x1_0_textline_ori |
| `threads` | CPU thread count | Constructor/runtime setting |
| `detLimitSide` | text detector limit side length | Per request |
| `detThresh` | text detector threshold | Per request |
| `detBoxThresh` | text detector box threshold | Per request |
| `detUnclipRatio` | text detector unclip ratio | Per request |
| `recScoreThresh` | text recognition score threshold | Per request |
| `recBatchSize` | text recognition batch size | Per request |
| Device / precision | CPU / FP32 | Fixed in v1 |
| Document orientation / unwarping | disabled | Outside v1 scope |

---

## References

- 4D component template: https://github.com/miyako/4d-component-template
- docling-4d: https://github.com/miyako/docling-4d
- extract-cli: https://github.com/miyako/extract-cli
- PaddleOCR: https://github.com/PaddlePaddle/PaddleOCR
- PaddleOCR C++ deployment overview: https://www.paddleocr.ai/latest/en/version3.x/inference_deployment/cpp_deployment/overview.html
- PaddleOCR C++ OCR pipeline: https://www.paddleocr.ai/v3.3.1/en/version3.x/deployment/cpp/OCR.html
- 4D SystemWorker: https://developer.4d.com/docs/API/SystemWorkerClass
