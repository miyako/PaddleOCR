---
title: Recognize text
description: Files, Blobs, pictures, single lines and batches.
---

Create one instance and keep it, for example in a process variable or a
singleton of your own. The first request loads the models; later requests are
much faster.

```4d
$ocr:=cs.paddleocr.OCR.new("small")

$result:=$ocr.recognizeFile($file)
$result:=$ocr.recognizeBlob($blob; "scan.png")
$result:=$ocr.recognizePicture($picture)
```

These calls block the calling process. In a form, use the
[asynchronous methods](../async/).

## The result

```4d
If ($result.ok)
	$text:=$result.value.text
	For each ($line; $result.value.lines)
		$topLeft:=$line.box[0]  // [x; y] in image pixels
	End for each
End if
```

`box` holds four corners, clockwise from the top left of the line as it is read.
An image without text is a success with empty `text`.

## Only find text

`detectFile` returns the positions without reading them, in about half the time.

## Only read one line

`recognizeLine` skips the search for text. Use it for an image that is already
cropped to a single line, such as a form field.

## Several files

```4d
$batch:=$ocr.recognizeBatch($folder.files())
For each ($result; $batch.value.results)
	// same shape as recognizeFile, in the order of the files
End for each
```

A damaged file produces an error for that file only.

## Small print

Large images are reduced to 1536 pixels on the longest side before the search
for text. If small print on a full page is missed, raise the limit:

```4d
$result:=$ocr.recognizeFile($file; {detLimitSide: 2560})
```

This takes longer and needs more memory. The reading itself always uses the
full resolution.
