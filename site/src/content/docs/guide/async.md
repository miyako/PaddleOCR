---
title: Asynchronous calls
description: Queue images, receive results in a callback, cancel and shut down.
---

```4d
$form:=Current form window
$job:=$ocr.recognizeAsync($file; Null; Formula(CALL FORM($form; "showText"; $1)))
```

The call returns at once with `{ok: True; jobId}`. The callback runs exactly
once per job, with the same result as `recognizeFile` plus `jobId`.

The callback runs in the instance's worker process. Use `CALL FORM` or
`CALL WORKER`, as above, to touch a form or data that belongs to another process.

## Order and cancelling

One instance works on one image at a time, in the order of the calls.

```4d
$cancelled:=$ocr.cancel($job.jobId)
```

This returns True if the job was still waiting. Its callback then receives the
error `cancelled`. An image already being read is finished.

## Shutting down

Stop everything when the host quits. In `On Exit`:

```4d
cs.paddleocr.OCR.new().terminateAll()
```

`terminate()` stops a single instance. It may be called at any time, and the
instance can be used again afterwards.

## When something goes wrong

A request that takes longer than `timeout` (120 seconds by default) fails with
`timeout`, and one whose process ends unexpectedly fails with `server_died`. Neither
is retried. The next request starts a new process.
