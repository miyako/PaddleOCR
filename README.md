# PaddleOCR for 4D

Read text from images in 4D, offline. `cs.paddleocr.OCR` runs
[PP-OCRv6](https://github.com/PaddlePaddle/PaddleOCR) on the CPU of the user's
own machine: no Python, no server to set up, no network access.

```4d
var $ocr : cs.paddleocr.OCR
var $result : Object

$ocr:=cs.paddleocr.OCR.new("small")
$result:=$ocr.recognizeFile(File("/RESOURCES/receipt.jpg"))
If ($result.ok)
	ALERT($result.value.text)
Else
	ALERT($result.error.message)
End if
```

* 50 languages, including Japanese, Chinese and English, without choosing one first
* Files, Blobs and 4D Pictures; whole pages, single lines or batches
* Text with position, confidence and reading order
* Upside-down lines are turned before they are read
* Synchronous calls, or asynchronous ones with a callback
* The models stay loaded between calls

**Status:** [0.1.0](https://github.com/miyako/PaddleOCR/releases/tag/0.1.0) is
released, signed for macOS and Windows. See [platform status](#platforms).

## Install

In the 4D Dependency manager, add the GitHub dependency `miyako/PaddleOCR`, or
edit the host's `Project/Sources/dependencies.json`:

```json
{
  "dependencies": {
    "PaddleOCR": {"github": "miyako/PaddleOCR", "tag": "0.1.0"}
  }
}
```

Alternatively, unzip the release into the host's `Components` folder. The
download is about 200 MB because all three models are included.

## Use

Create one instance and keep it. The first request starts the OCR process and
loads the models; later requests reuse them.

```4d
// Any process: the callback runs in the instance's worker
$job:=$ocr.recognizeAsync($file; Null; Formula(CALL FORM($form; "showText"; $1)))

// Only find the text regions
$regions:=$ocr.detectFile($file)

// Small print on a full page scan
$result:=$ocr.recognizeFile($file; {detLimitSide: 2560})

// On Exit
cs.paddleocr.OCR.new().terminateAll()
```

Calls never throw. They return `{ok: True; value}` or
`{ok: False; error: {code; message; details}}`. The
[class reference](component/PaddleOCR/Documentation/Classes/OCR.md) lists every
method, option, limit and error code.

### Choosing a model

| Model | Languages | Size | Photo, 37 lines | A4 scan, 300 dpi | Peak memory |
| --- | --- | --- | --- | --- | --- |
| `tiny` | 49, **no Japanese** | 7 MB | 0.3 s | | 0.7 GB |
| `small` | 50 | 31 MB | 0.7 s | 1.6 s | 0.7 GB; 1.3 GB for the scan |
| `medium` | 50 | 139 MB | 2.3 s | 5.3 s | 1.7 GB; 3.9 GB for the scan |

Measured on an Apple M5 Pro with the models already loaded. A lower
`detLimitSide` reduces both time and memory.

None of the models reads Korean, Cyrillic, Arabic or Thai.

## Platforms

| Platform | OCR | Tested |
| --- | --- | --- |
| macOS 13 or later, Apple silicon | Yes | CLI and 4D 20.7 (tool4d) |
| Windows x64, processor with AVX2 | Yes | CLI only; not yet inside 4D |
| macOS, Intel | No | `unsupported_target` is returned |
| Windows on ARM | No | |

4D 20.7 LTS or later is expected. The component calls a separate program, so a
crash during recognition cannot take 4D down.

## Command line

The component contains a self-contained program that also works alone:

```sh
paddle-ocr scan.png --model-dir path/to/models
paddle-ocr scan.png --to json --model-dir path/to/models
```

| Command | Output |
| --- | --- |
| `paddle-ocr IMAGE` | Text; `--to json` or `--to jsonl` for positions and scores |
| `paddle-ocr serve` | JSON lines on stdin and stdout, for the component |
| `paddle-ocr --capabilities` | Models, languages, options and limits |
| `paddle-ocr --version` | `{"protocol":1,"version":"21.0.2"}` |

`paddle-ocr --help` lists the options. [DESIGN.md](DESIGN.md) specifies the
protocol and records the measurements behind the defaults.

## Build

Needs Python 3.12, CMake, Ninja and Xcode (macOS) or Visual Studio 2022 (Windows).

```sh
python3 -m pip install -r cli/deps/requirements.txt -r tooling/requirements-workflow.txt
python3 scripts/fetch_models.py         # pinned models from Hugging Face
python3 cli/deps/build_sdk.py           # static Paddle Inference and OpenCV; slow, once
python3 scripts/build_cli.py --target macos-arm64
python3 -m unittest discover -s tests
```

Every source and model is pinned by commit and SHA-256 in
[cli/deps/upstream.json](cli/deps/upstream.json). Component tests, packaging and
acceptance follow [AGENTS.md](AGENTS.md).

### Releases

**CI** builds and tests, and combined **Build** on `main` bumps, synchronizes,
validates and publishes the prepared source. [release-policy.json](release-policy.json)
requires every release to be signed: the macOS program and disk image with a
Developer ID and Apple notarization, the Windows program through
[4d-windows-signing](https://github.com/miyako/4d-windows-signing). **Windows
signing canary** tests the latter without publishing.

Before the first release, the repository owner runs
`zsh scripts/set-release-secrets.sh miyako/PaddleOCR` (see the
[credential guide](AGENTS.md#user-owned-credential-setup-and-reuse)) and has the
repository enrolled in the signing service. To check the workflows
([workflow-contract.json](workflow-contract.json)), install
`tooling/requirements-workflow.txt` and run
`python3 scripts/workflow_contract.py --root .`.

Release tags are prefix-free: `0.1.0`, not `v0.1.0`. They do not support
[Follow 4D version](https://blog.4d.com/follow-4d-version-a-smarter-way-to-manage-your-dependencies/),
which expects tags such as `20.2.3` or `20R3.2`.

### Website

`site` holds the [feature site](https://miyako.github.io/PaddleOCR/) (Astro);
`npm run build` there writes it to `docs`.

## Licenses

This project is [MIT licensed](LICENSE). Paddle Inference, PaddleOCR, PP-OCRv6
and OpenCV are under Apache 2.0. All notices are in the component's
`Resources/licenses` folder.


## Component package layout and releases

The authoritative component version is stored in the root `Info.plist` and is
synchronized with `package.json`, `template.json`, CLI metadata, documentation
and host contracts. Release archives contain `<repository>.4dbase/Contents/`
with `Contents/Info.plist` and the component resources under `Contents/`.

For tool4d 20.8 host acceptance only, `scripts/test_4d.py` stages a temporary
exact-byte runtime view with the archived `.4DZ`, `Resources`, and `Libraries`
adjacent to one another. This view is test-only and is never substituted for the
strict `Contents/`-based release ZIP.

Run **Build** on `main` with the optional semantic `mode` input (patch is the
default). One dispatch bumps and synchronizes the plist and other version
surfaces, commits the prepared source, validates that exact commit, and uses
the bumped version as the prefix-free tag. The former standalone version-bump
workflow is no longer used. Existing tags, releases and signing policy entries
are not rewritten.
