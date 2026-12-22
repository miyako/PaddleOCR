---
title: Choose a model
description: Differences between tiny, small and medium.
---

All three are included. Choose one when you create the instance.

| Model | Languages | Size | Photo, 37 lines | A4 scan, 300 dpi | Peak memory |
| --- | --- | --- | --- | --- | --- |
| `tiny` | 49, **no Japanese** | 7 MB | 0.3 s | | 0.7 GB |
| `small` | 50 | 31 MB | 0.7 s | 1.6 s | 0.7 GB; 1.3 GB for the scan |
| `medium` | 50 | 139 MB | 2.3 s | 5.3 s | 1.7 GB; 3.9 GB for the scan |

Measured on an Apple M5 Pro with the models already loaded. Memory depends on
the image; a lower `detLimitSide` reduces it.

Start with `small`. Try `medium` if it misreads your documents, for example poor
scans or dense characters. Use `tiny` where speed matters and there is no
Japanese.

`$ocr.capabilities()` returns the exact language codes of each model. Korean,
Cyrillic, Arabic and Thai are in none of them.

Each instance loads its own copy, so two instances need twice the memory.
