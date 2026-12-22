# _Jobs (internal convention)

The registry of instances and jobs in `Storage.paddleocr`, shared by all
processes, and the only code that posts to worker processes. Use [OCR](OCR.md)
instead.

Each instance has a generation, which is part of its worker's name. `terminate`
moves to the next generation, so a request made later never reaches a worker that
is ending. Registration and posting happen inside one `Use`.

Temporary files of `recognizeBlob` and `recognizePicture` live in
`<temporary folder>/paddleocr-4d/<instance>` and are deleted after each job,
whatever its outcome.
