---
title: "Tutorial: receipts to CSV"
description: Build a small 4D project that reads a folder of receipts and lists their totals.
---

You will read one receipt, pick out its total, and turn a whole folder into a CSV
file that says which receipts need a second look. Then you will do the same from a
form without blocking it.

You need 4D 20.7 or later and a project with [PaddleOCR installed](../install/).

## 1. Read one receipt

Save this sample as `lunch.png` in a new folder called `receipts` on your desktop.

<a href="/PaddleOCR/samples/lunch.png" download><img src="/PaddleOCR/samples/lunch.png" width="288" height="360" alt="Japanese restaurant receipt with a total of 2,002 yen"></a>

Create a method, paste this and run it:

```4d
var $ocr : cs.paddleocr.OCR
var $result : Object

$ocr:=cs.paddleocr.OCR.new("small")
$result:=$ocr.recognizeFile(Folder(fk desktop folder).file("receipts/lunch.png"))
ALERT($result.ok ? $result.value.text : $result.error.message)
$ocr.terminate()
```

The alert shows the text in reading order. Words on the same height share a row, so
the total is one line of text, although its label and amount are far apart on the
paper:

```text
みどり食堂
東京都渋谷区神南一丁目
領収書
醤油ラーメン 850円
焼き餃子 420円
生ビール 550円
小計 1,820円
消費税 182円
合計 2,002円
ありがとうございました
```

## 2. Pick out the total

合計 means "total". Create the method `receiptRead`. It looks for a row made of that
word, an amount and 円 (yen):

```4d
#DECLARE($ocr : cs.paddleocr.OCR; $file : 4D.File)->$receipt : Object

var $result : Object
var $row; $amount : Text
var $score : Real
ARRAY LONGINT($pos; 0)
ARRAY LONGINT($len; 0)

$receipt:={file: $file.fullName; total: ""; check: "no total"}

$result:=$ocr.recognizeFile($file)
If (Not($result.ok))
	$receipt.check:=$result.error.code
	return
End if

For each ($row; Split string($result.value.text; "\n"))
	If (Match regex("^合計\\s*([0-9,]+)\\s*円$"; $row; 1; $pos; $len))
		$amount:=Substring($row; $pos{1}; $len{1})
		$receipt.total:=Replace string($amount; ","; "")
		$score:=$result.value.lines.query("text = :1"; "@"+$amount+"@").min("score")
		$receipt.check:=$score<0.9 ? "uncertain" : ""
	End if
End for each
```

Two things to notice:

- **Errors are results.** A damaged file does not stop the method. `$result.ok` is
  False and `$result.error.code` says why.
- **Check the score that matters.** Every line has a `score` from 0 to 1. The method
  looks at the amount only: a doubtful shop name does not make the total doubtful.

For other receipts, change the expression. `"(?i)^total\\s*\\$?\\s*([0-9,.]+)$"` finds
an English one in dollars.

## 3. Read the folder

Create `receiptsToCSV`:

```4d
#DECLARE($folder : 4D.Folder)->$csv : 4D.File

var $ocr : cs.paddleocr.OCR
var $file : 4D.File
var $receipt : Object
var $rows : Collection

$ocr:=cs.paddleocr.OCR.new("small")
$rows:=["file,total,check"]

For each ($file; $folder.files())
	If ([".png"; ".jpg"; ".jpeg"].includes($file.extension))
		$receipt:=receiptRead($ocr; $file)
		$rows.push([$receipt.file; $receipt.total; $receipt.check].join(","))
	End if
End for each

$ocr.terminate()

$csv:=$folder.file("receipts.csv")
$csv.setText($rows.join("\n"); "UTF-8")
```

Run it:

```4d
SHOW ON DISK(receiptsToCSV(Folder(fk desktop folder).folder("receipts")).platformPath)
```

With the sample, a photo of a letter and a damaged file in the folder, `receipts.csv`
holds:

```text
file,total,check
letter.png,,no total
broken.png,,decode_failed
lunch.png,2002,
```

An empty last column means nothing needs attention. The files come in no particular
order.

The instance is created once, outside the loop. The first receipt waits for the
models to load; the others do not.

## 4. Keep a form responsive

`recognizeFile` blocks its process, which would freeze a form. Use `recognizeAsync`
there. Create a form named `Receipts` with a list box on the collection
`Form.receipts`, one column showing `This.text`, and a text object showing
`Form.waiting`. Enable the events **On Load** and **On Unload**.

The form method queues every receipt and returns at once:

```4d
var $file : 4D.File
var $window : Integer

Case of
	: (Form event code=On Load)
		Form.receipts:=[]
		Form.waiting:=0
		Form.ocr:=cs.paddleocr.OCR.new("small")
		$window:=Current form window
		For each ($file; Form.folder.files())
			If ([".png"; ".jpg"; ".jpeg"].includes($file.extension))
				Form.waiting:=Form.waiting+1
				Form.ocr.recognizeAsync($file; Null; Formula(CALL FORM($window; "receiptArrived"; $1)))
			End if
		End for each

	: (Form event code=On Unload)
		Form.ocr.terminate()
End case
```

Each result arrives in the project method `receiptArrived`. `CALL FORM` runs it in
the form's own process, where `Form` is available:

```4d
#DECLARE($result : Object)

Form.waiting:=Form.waiting-1
If ($result.ok)
	Form.receipts.push({text: $result.value.text})
Else
	Form.receipts.push({text: $result.error.message})
End if
Form.receipts:=Form.receipts
```

Open it:

```4d
var $window : Integer
$window:=Open form window("Receipts")
DIALOG("Receipts"; {folder: Folder(fk desktop folder).folder("receipts")})
CLOSE WINDOW($window)
```

The rows appear one by one while the window stays usable. Closing it stops the OCR
process and cancels what is still waiting.

## 5. Clean up when 4D quits

Add this to the database method **On Exit**, so that no OCR process outlives 4D:

```4d
cs.paddleocr.OCR.new().terminateAll()
```

## Next steps

- Compare the [models](../models/) on your own documents.
- See every method and error code in the [API reference](../../reference/ocr/).
