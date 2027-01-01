# OCR

`cs.paddleocr.OCR` recognizes text in images, offline, on macOS (Apple silicon)
and Windows x64. One instance keeps one OCR process running, so the models are
loaded once and later calls are fast. Create one instance and reuse it.

```4d
var $ocr : cs.paddleocr.OCR
var $result : Object

$ocr:=cs.paddleocr.OCR.new("small")
$result:=$ocr.recognizeFile(File("/RESOURCES/scan.png"))
If ($result.ok)
	ALERT($result.value.text)
Else
	ALERT($result.error.code+": "+$result.error.message)
End if
$ocr.terminate()
```

## Constructor

`cs.paddleocr.OCR.new({model : Text {; options : Object}})`

| Model | Languages | Use |
| --- | --- | --- |
| `"tiny"` | 49, **no Japanese** | Smallest and fastest |
| `"small"` (default) | 50, including Japanese | General use |
| `"medium"` | 50, including Japanese | Best accuracy; about 3 times slower than small |

| Option | Default | Meaning |
| --- | --- | --- |
| `threads` | 0 | CPU threads, 1–64; 0 chooses automatically |
| `timeout` | 120 | Seconds a request may run |
| `startupTimeout` | 30 | Seconds to wait for the models to load |
| `target` | current platform | `"macOS-universal"` or `"Windows-x64"` |
| any OCR option | see below | Default for every call |

The constructor never fails. With an invalid model or option, every method
returns the same `invalid_options` error. Nothing is started before the first
request.

## Recognition

| Method | Input |
| --- | --- |
| `recognizeFile(file {; options})` | `4D.File`; the file is read in place |
| `recognizeBlob(blob {; name {; options}})` | Blob or `4D.Blob` holding an encoded image |
| `recognizePicture(picture {; options})` | 4D Picture, sent as PNG |
| `recognizeBatch(files {; options})` | Collection of `4D.File` |
| `detectFile(file {; options})` | Finds text regions without reading them |
| `recognizeLine(file {; options})` | Reads an image that holds a single line |

PNG, JPEG, BMP, TIFF (first page) and WebP are supported, up to 64 MiB and 100
megapixels. The format is detected from the content.

These methods block the calling process until the result is there. Do not call
them from a process that serves a form; use a worker or the asynchronous methods.

```4d
{ok: True; value: {width; height; text; lines; elapsedMs}}
{ok: False; error: {code; message; details}}
```

`text` is the page in reading order, one row per line. Each entry of `lines` has
`text`, `score`, `detScore` (Null for `recognizeLine`), `angle` (0 or 180) and
`box`: four `[x; y]` corners, clockwise from the line's top left, in pixels of the
image after its EXIF orientation was applied. `detectFile` returns only `detScore`
and `box`. An image without text is a success with empty `text`.

`recognizeBatch` returns `{ok: True; value: {results; succeeded; failed}}`.
`results` has one ordinary result per file, in order; one bad file does not stop
the others.

### OCR options

| Option | Default | Range |
| --- | --- | --- |
| `orientation` | True | Turns upside-down lines before reading them |
| `detLimitSide` | 1536 | 64–4000; longest side used for detection. Raise it for small print, lower it for speed |
| `detThresh` | 0.3 | 0–1 |
| `detBoxThresh` | 0.6 | 0–1 |
| `detUnclipRatio` | 1.5 | 0.5–5 |
| `recScoreThresh` | 0 | 0–1; drops lines read with less confidence |
| `recBatchSize` | 1 | 1–64 |
| `timeout` | instance | Seconds, for this call only |

`detectFile` accepts only the `det…` options and `recognizeLine` only the others.
An option that has no effect on a call is an `invalid_options` error; instance
defaults that do not apply are ignored.

## Asynchronous calls

```4d
$job:=$ocr.recognizeAsync($file; Null; Formula(onRecognized($1)))
$job:=$ocr.recognizeBlobAsync($blob; "scan.png"; Null; Formula(onRecognized($1)))
$cancelled:=$ocr.cancel($job.jobId)
```

A queued job returns `{ok: True; jobId}`. Invalid arguments return an error, and
the callback is then not called. Otherwise the callback runs exactly once, with
the synchronous result plus `jobId`. It runs in the instance's worker process,
not in yours: use `CALL FORM` or `CALL WORKER` to update a form or your own data.

Requests of one instance run one at a time, in the order they were made.
`cancel` returns True if the job was still waiting; its callback then receives
`cancelled`. A running recognition is not interrupted, except by `terminate()`.

## Lifecycle

| Method | Result |
| --- | --- |
| `status()` | `{state; model; pid; queued}`; `state` is `idle`, `starting`, `ready`, `busy` or `dead` |
| `terminate({seconds})` | Stops the process and cancels its jobs; waits up to 10 seconds by default |
| `terminateAll({seconds})` | The same for every instance |
| `version()` | `value` is `{"protocol":1,"version":"21.0.1"}` |
| `capabilities()` | `value` lists models, languages, options and limits |

`terminate()` may be called at any time, repeatedly, and before first use. The
next request starts a new process. Call `terminateAll` in **On Exit**; a new
instance is enough:

```4d
cs.paddleocr.OCR.new().terminateAll()
```

If a request times out or the process dies, that request fails and is not
retried. The next one starts a new process.

Each instance loads its own copy of the models: with a 300 dpi A4 scan,
`small` peaks at about 1.3 GB of memory and `medium` at 3.9 GB. A lower
`detLimitSide` reduces this. Use several instances only when you
need parallel work and have the memory.

## Errors

| Code | Meaning |
| --- | --- |
| `invalid_options` | A bad argument or option; `details.field` names it |
| `io_failed` | The file does not exist or cannot be read |
| `decode_failed` | Not a supported image, damaged, or too large |
| `inference_failed` | Recognition failed |
| `timeout` | No answer in time |
| `cancelled` | Cancelled, or stopped by `terminate()` |
| `server_died` | The process exited or answered incorrectly |
| `launch_failed` | The executable is missing or could not start |
| `unsupported_target` | No OCR for this platform, such as an Intel Mac |
| `model_missing`, `model_integrity_failed` | The installed models are incomplete or altered |

Branch on `code`; messages may change. `version()` and `capabilities()` run the
executable once and report the codes of [_Process](_Process.md).
