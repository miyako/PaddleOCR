# _Server (internal convention)

Controls one `paddle-ocr serve` process from inside a 4D worker process. Use
[OCR](OCR.md) instead.

* The object is stored in the worker's process variable `PADDLEOCR_Server` and is
  also the options object of its `4D.SystemWorker`.
* `SystemWorker.wait()` delivers other pending messages of its process. `post`
  therefore only appends to a queue, and the outermost call drains it. This keeps
  requests in order and one at a time.
* `onData` collects Blob chunks and decodes them only when the buffer ends with
  LF, so chunks may split multibyte characters. More than 64 MiB is an error.
* The last 64 KiB of stderr are kept; errors carry at most 4 KiB of it.
* A timeout, invalid frame or unexpected exit ends the process. The next request
  starts a new one.
* A process that refuses to start explains itself with a JSON error on stderr,
  which becomes the result (`model_missing`, `unsupported_target`).
