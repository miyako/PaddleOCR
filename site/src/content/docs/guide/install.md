---
title: Install
description: Add PaddleOCR to a 4D project.
---

:::note
Version 0.1.0 has not been published yet. These steps apply once it is on the
[releases page](https://github.com/miyako/PaddleOCR/releases).
:::

## With the Dependency manager

Add the GitHub dependency `miyako/PaddleOCR`, or edit the host's
`Project/Sources/dependencies.json`:

```json
{
  "dependencies": {
    "PaddleOCR": {"github": "miyako/PaddleOCR", "tag": "0.1.0"}
  }
}
```

## By hand

Unzip the release into the host project's `Components` folder.

## Check it

```4d
$ocr:=cs.paddleocr.OCR.new()
$result:=$ocr.version()
// $result.value.version is the component's version
```

## Requirements

- 4D 20.7 or later
- macOS 13 or later on Apple silicon, or Windows x64 with a processor that supports AVX2
- About 1.5 GB of free memory for the default model
