---
title: Command line
description: Use the bundled program without 4D.
---

The component's `Resources/bin` folder holds a self-contained program.

```sh
paddle-ocr scan.png --model-dir path/to/models
paddle-ocr scan.png --to json --model-dir path/to/models
paddle-ocr scans/ --recursive --output-dir text --model-dir path/to/models
```

| Command | Purpose |
| --- | --- |
| `paddle-ocr <image>` | Recognize text |
| `paddle-ocr detect <image>` | Find text regions |
| `paddle-ocr recognize <image>` | Read a single-line image |
| `paddle-ocr serve` | Answer JSON lines on stdin, as the component uses it |
| `paddle-ocr verify` | Check the model files |
| `paddle-ocr --capabilities` | Models, languages, options and limits |

Results go to stdout, diagnostics to stderr. The [design document](../../reference/design/)
specifies the options, exit codes and protocol.
