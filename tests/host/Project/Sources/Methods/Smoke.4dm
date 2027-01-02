//%attributes = {"invisible":true}
var $ignored : Integer
var $parameter; $name; $target : Text
var $request; $result; $report : Object
var $tool : cs.paddleocr.OCR
var $requestFile; $statusFile : 4D.File
var $renamedExecutable : 4D.File
var $cases; $chunks : Collection
var $ocr; $other; $job : Object
var $images; $models : 4D.Folder
var $image : 4D.File
var $picture : Picture
var $blob; $chunk : Blob
var $i; $size; $length : Integer
var $server : cs.paddleocr._Server
var $invalid : Variant
var HOST_StatusFile : 4D.File
var HOST_Phase : Text
var HOST_PreviousHandler : Text
$ignored:=Get database parameter(User param value; $parameter)
If (Is Windows)
	$requestFile:=File($parameter; fk platform path)
Else
	$requestFile:=File($parameter; fk posix path)
End if
$request:=JSON Parse($requestFile.getText())
If (Is Windows)
	$statusFile:=File($request.status; fk platform path)
Else
	$statusFile:=File($request.status; fk posix path)
End if
$statusFile.setText("{\"success\":false,\"phase\":\"starting\"}")
HOST_StatusFile:=$statusFile
Host_step("constructor")
HOST_PreviousHandler:=Method called on error(ek local)
ON ERR CALL("Host_error"; ek local)
$target:="macOS-universal"
If (Is Windows)
	$target:="Windows-x64"
End if
$tool:=cs.paddleocr.OCR.new("small"; New object("target"; $target))
$images:=Folder("/RESOURCES").folder("fixtures")
Use (Storage)
	Storage.host:=New shared object("calls"; New shared collection)
End use
$report:=New object("success"; True; "finished"; False; "cases"; New collection)
$report.compiled:=cs.paddleocr._CLI.new("paddle-ocr"; $target).compiled
Host_step("renamed executable")
If (Is Windows)
	$renamedExecutable:=File($request.executable; fk platform path)
Else
	$renamedExecutable:=File($request.executable; fk posix path)
End if
$report.renamedExecutable:=cs.paddleocr._Process.new().execute($renamedExecutable; New collection("--version"))
If (Not($report.renamedExecutable.ok))
	$report.success:=False
End if
Host_step("feature cases")
If ($request.expectCompiled#$report.compiled)
	$report.success:=False
End if
// tool4d 20.8 is staged with the compiled .4DZ, Resources and Libraries
// adjacent under Components/, while the source component stays in its .4dbase.
$models:=Folder("/PACKAGE").folder("Components").folder("PaddleOCR.4dbase").folder("Resources").folder("models")
If ($report.compiled)
	$models:=Folder("/PACKAGE").folder("Components").folder("Resources").folder("models")
End if
// Each case is the one-shot CLI's own envelope; its value comes from the
// persistent server, so the contract compares both paths with one golden text.
For each ($name; New collection("receipt-ja.png"; "letter-en.png"; "sign-zh.png"; "rotated-180.png"; "exif-rotated.jpg"; "single-line.png"))
	$image:=$images.file($name)
	$result:=cs.paddleocr._CLI.new("paddle-ocr"; $target).execute(New collection($image; "--model-dir"; $models))
	$job:=$tool.recognizeFile($image)
	If ($result.ok & $job.ok)
		$result.value:=New object("text"; $job.value.text; "width"; $job.value.width; "height"; $job.value.height; "lines"; $job.value.lines.length)
	Else
		$result.failure:=$job
		$report.success:=False
	End if
	$report.cases.push($result)
End for each
$report.fileArgument:=$report.cases[0]
Host_step("feature inputs")
$image:=$images.file("receipt-ja.png")
$report.file:=$tool.recognizeFile($image)
$report.blob:=$tool.recognizeBlob($image.getContent(); "scan.png")
READ PICTURE FILE($image.platformPath; $picture)
$report.picture:=$tool.recognizePicture($picture)
$report.line:=$tool.recognizeLine($images.file("single-line.png"))
$report.detect:=$tool.detectFile($image; New object("detLimitSide"; 960))
$report.batch:=$tool.recognizeBatch(New collection($images.file("letter-en.png"); $images.file("missing.png"); $images.file("sign-zh.png")))
$report.blank:=$tool.recognizeFile($images.file("blank.png"))
$report.ready:=$tool.status()
CLEAR VARIABLE($picture)
Host_step("feature errors")
$report.errors:=New object
$report.errors.nullFile:=$tool.recognizeFile(Null)
$report.errors.text:=$tool.recognizeFile("/tmp/scan.png")
$report.errors.missing:=$tool.recognizeFile($images.file("missing.png"))
$report.errors.unknownOption:=$tool.recognizeFile($image; New object("language"; "ja"))
$report.errors.inapplicable:=$tool.detectFile($image; New object("orientation"; True))
$report.errors.range:=$tool.recognizeFile($image; New object("detLimitSide"; 1))
$report.errors.decode:=$tool.recognizeFile($requestFile)
$report.errors.emptyBlob:=$tool.recognizeBlob(Null; "scan.png")
$report.errors.emptyPicture:=$tool.recognizePicture($picture)
$report.errors.model:=cs.paddleocr.OCR.new("large").recognizeFile($image)
$report.errors.threads:=cs.paddleocr.OCR.new("small"; New object("threads"; 0.5)).recognizeFile($image)
$report.errors.batch:=$tool.recognizeBatch($image)
$report.errors.callback:=$tool.recognizeAsync($image; Null; Null)
$report.errors.target:=cs.paddleocr.OCR.new("small"; New object("target"; "unsupported-arm-target")).recognizeFile($image)
$report.shared:=cs.paddleocr.OCR.new("small"; New object("recScoreThresh"; 0.5; "threads"; 2)).detectFile($image)
Host_step("asynchronous queue")
$ocr:=cs.paddleocr.OCR.new("small"; New object("target"; $target))
$job:=$ocr.recognizeAsync($images.file("letter-en.png"); Null; Formula(Host_done("first"; $1)))
$other:=$ocr.recognizeBlobAsync($image.getContent(); "scan.png"; Null; Formula(Host_done("second"; $1)))
$result:=$ocr.recognizeAsync($image; Null; Formula(Host_done("third"; $1)))
$report.queued:=$ocr.status()
// The worker may already have taken the first job, never the second.
$report.queued.othersWait:=($report.queued.queued>=2)
$report.async:=New object("job"; $job; "cancelled"; $ocr.cancel($other.jobId); "again"; $ocr.cancel($other.jobId); "unknown"; $ocr.cancel("none"))
$report.async.calls:=Host_await(3; 60)
$report.async.ids:=($report.async.calls[0].jobId=$job.jobId) & ($report.async.calls[1].jobId=$other.jobId) & ($report.async.calls[2].jobId=$result.jobId)
$report.async.finished:=$ocr.cancel($job.jobId)
Host_step("call inside a callback")
$job:=$ocr.recognizeAsync($images.file("letter-en.png"); Null; Formula(Host_reentrant($ocr; $image; $1)))
$report.reentrant:=Host_await(2; 60)
Host_step("timeout and recovery")
$report.timeout:=$ocr.recognizeFile($image; New object("timeout"; 0.001))
$report.afterTimeout:=$ocr.recognizeFile($image)
Host_step("server death and recovery")
$i:=$ocr.status().pid
If (Is Windows)
	LAUNCH EXTERNAL PROCESS("taskkill /F /PID "+String($i))
Else
	LAUNCH EXTERNAL PROCESS("/bin/kill -9 "+String($i))
End if
DELAY PROCESS(Current process; 30)
$report.afterKill:=$ocr.recognizeFile($image)
$report.respawned:=$ocr.status().pid#$i
Host_step("termination")
$job:=$ocr.recognizeAsync($image; Null; Formula(Host_done("running"; $1)))
$other:=$ocr.recognizeAsync($image; Null; Formula(Host_done("waiting"; $1)))
DELAY PROCESS(Current process; 3)
$report.terminate:=New object("result"; $ocr.terminate(); "status"; $ocr.status(); "calls"; Host_await(2; 20))
$report.terminate.again:=$ocr.terminate()
$report.terminate.unused:=cs.paddleocr.OCR.new().terminate()
$report.afterTerminate:=$ocr.recognizeFile($image)
$report.capabilities:=$tool.capabilities()
$report.terminateAll:=cs.paddleocr.OCR.new().terminateAll()
$report.stopped:=New collection($ocr.status(); $tool.status())
Host_step("frame boundaries")
// One long Japanese frame, delivered in chunks that split its characters.
$server:=cs.paddleocr._Server.new()
CONVERT FROM TEXT("{\"protocol\":1,\"text\":\""+("日本語の長い応答"*8000)+"\"}\n{\"protocol\":1}\n"; "UTF-8"; $blob)
$size:=BLOB size($blob)
$i:=0
While ($i<$size)
	$length:=Choose(($size-$i)<1021; $size-$i; 1021)
	SET BLOB SIZE($chunk; 0)
	COPY BLOB($blob; $chunk; $i; 0; $length)
	$server.onData(Null; New object("data"; 4D.Blob.new($chunk)))
	$i+=$length
End while
$report.frames:=New object("bytes"; $size; "count"; $server.lines.length; "exact"; $server.lines[0]=("{\"protocol\":1,\"text\":\""+("日本語の長い応答"*8000)+"\"}"); "last"; $server.lines[1])
Host_step("version")
$result:=$tool.version()
$report.version:=$result
If (Not($result.ok))
	$report.success:=False
Else
	If ($result.value.version#"21.0.1")
		$report.success:=False
	End if
End if
Host_step("missing executable")
$result:=cs.paddleocr._CLI.new("missing-cli"; $target).execute(New collection("--version"))
$report.missing:=$result
If ($result.error.code#"missing_executable")
	$report.success:=False
End if
$result:=cs.paddleocr.OCR.new("small"; New object("target"; "unsupported-arm-target")).version()
$report.unsupported:=$result
If ($result.error.code#"unsupported_architecture")
	$report.success:=False
End if
Host_step("launch failure")
$result:=cs.paddleocr._Process.new().execute($requestFile; New collection)
$report.launch:=$result
If ($result.error.code#"launch_failed")
	$report.success:=False
End if
Host_step("malformed protocol")
$result:=$tool._decode(New object("ok"; True; "stdout"; "not json"; "stderr"; ""; "exitCode"; 0); "message")
$report.protocol:=$result
If ($result.error.code#"invalid_protocol")
	$report.success:=False
End if
$report.protocolTypes:=New collection
For each ($name; New collection("{\"protocol\":true,\"message\":\"invalid\"}"; "{\"protocol\":false,\"message\":\"invalid\"}"))
	$result:=$tool._decode(New object("ok"; True; "stdout"; $name; "stderr"; ""; "exitCode"; 0); "message")
	$report.protocolTypes.push($result)
	If ($result.ok | ($result.error.code#"invalid_protocol"))
		$report.success:=False
	End if
End for each
$result:=$tool._decode(New object("ok"; True; "stdout"; "{\"protocol\":null,\"message\":\"invalid\"}"; "stderr"; ""; "exitCode"; 0); "message")
$report.protocolNull:=$result
If ($result.ok | ($result.error.code#"invalid_protocol"))
	$report.success:=False
End if
$report.protocolScalars:=New collection
For each ($name; New collection("true"; "false"; "null"; "1"; "[]"))
	$result:=$tool._decode(New object("ok"; True; "stdout"; $name; "stderr"; ""; "exitCode"; 0); "message")
	$report.protocolScalars.push($result)
	If ($result.ok | ($result.error.code#"invalid_protocol"))
		$report.success:=False
	End if
End for each
$report.rejectedArguments:=New collection
Host_step("scalar arguments")
For each ($invalid; New collection(123; 1.25; True; False; Null; Current date; Current time; New collection; New object))
	$result:=cs.paddleocr._Process.new().execute($requestFile; New collection($invalid))
	$report.rejectedArguments.push(New object("type"; Value type($invalid); "result"; $result))
	If ($result.ok | ($result.error.code#"invalid_argument"))
		$report.success:=False
	End if
End for each
$report.rejectedNul:=New collection
Host_step("NUL arguments")
For each ($name; New collection(Char(0)+"prefix"; "middle"+Char(0)+"suffix"; "trailing"+Char(0)))
	$result:=cs.paddleocr._Process.new().execute($requestFile; New collection($name))
	$report.rejectedNul.push($result)
	If ($result.ok | ($result.error.code#"invalid_argument"))
		$report.success:=False
	End if
End for each
$report.missingFile:=cs.paddleocr._Process.new().execute(Null; New collection)
$report.missingArguments:=cs.paddleocr._Process.new().execute($requestFile; Null)
If ($report.missingFile.ok | ($report.missingFile.error.code#"invalid_argument"))
	$report.success:=False
End if
If ($report.missingArguments.ok | ($report.missingArguments.error.code#"invalid_argument"))
	$report.success:=False
End if
Host_step("Folder argument")
$report.folderArgument:=cs.paddleocr._CLI.new("paddle-ocr"; $target).execute(New collection("verify"; "--model"; "tiny"; "--model-dir"; $models))
If (Not($report.folderArgument.ok))
	$report.success:=False
End if
$report.finished:=True
ON ERR CALL(HOST_PreviousHandler; ek local)
$statusFile.setText(JSON Stringify($report))
HOST_StatusFile:=Null
HOST_Phase:=""
HOST_PreviousHandler:=""
QUIT 4D
