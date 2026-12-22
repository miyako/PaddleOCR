// Controller of one `paddle-ocr serve` process, living in a 4D worker process.
//
// The controller survives between CALL WORKER messages in the worker's process
// variable PADDLEOCR_Server, because a SystemWorker belongs to the process that
// created it. The object is itself the SystemWorker's options.
//
// SystemWorker.wait() delivers other pending messages of its process while it
// waits. A message therefore only appends to the queue, and the outermost one
// drains it: requests stay FIFO and single-flight.

property dataType : Text
property hideWindow : Boolean
property currentDirectory : 4D.Folder
property worker : 4D.SystemWorker
property buffer : Object
property lines : Collection
property diagnostics : Text
property sequence : Integer
property overflow : Boolean
property queue : Collection
property draining : Boolean

Class constructor
	This.queue:=New collection
	This.draining:=False
	This.dataType:="blob"
	This.hideWindow:=True
	This.worker:=Null
	This._reset()

Function _reset
	var $empty : Blob
	This.buffer:=New object("blob"; 4D.Blob.new($empty))
	This.lines:=New collection
	This.diagnostics:=""
	This.sequence:=0
	This.overflow:=False

// MARK: - SystemWorker events (called while this process waits)

// stdout arrives in arbitrary chunks. Text is decoded only once the buffer ends
// with LF, so a multibyte character split between chunks is never decoded early.
Function onData($worker : 4D.SystemWorker; $event : Object)
	var $buffer; $chunk : Blob
	var $size : Integer
	var $line : Text
	$buffer:=This.buffer.blob
	$chunk:=$event.data
	$size:=BLOB size($buffer)
	If (($size+BLOB size($chunk))>67108864)
		This.overflow:=True
		return
	End if
	If (BLOB size($chunk)=0)
		return
	End if
	COPY BLOB($chunk; $buffer; 0; $size; BLOB size($chunk))
	$size:=BLOB size($buffer)
	If ($buffer{$size-1}=10)
		For each ($line; Split string(Convert to text($buffer; "UTF-8"); "\n"; sk ignore empty strings))
			This.lines.push($line)
		End for each
		SET BLOB SIZE($buffer; 0)
	End if
	This.buffer.blob:=4D.Blob.new($buffer)

// Keeps the last 64 KiB of diagnostics.
Function onDataError($worker : 4D.SystemWorker; $event : Object)
	var $chunk : Blob
	$chunk:=$event.data
	This.diagnostics+=Convert to text($chunk; "UTF-8")
	If (Length(This.diagnostics)>65536)
		This.diagnostics:=Substring(This.diagnostics; Length(This.diagnostics)-65535)
	End if

// MARK: - Worker entry points

// Message of _Jobs: {request; signal; callback} runs a job, {stop} ends the
// worker process.
Function post($item : Object)
	var PADDLEOCR_Server : cs._Server
	If (PADDLEOCR_Server=Null)
		PADDLEOCR_Server:=cs._Server.new()
	End if
	PADDLEOCR_Server.queue.push($item)
	If (Not(PADDLEOCR_Server.draining))
		PADDLEOCR_Server.drain()
	End if

// A synchronous call made inside a callback runs at once, in that callback's
// own process, while the server is free.
Function runInline($item : Object)
	var PADDLEOCR_Server : cs._Server
	PADDLEOCR_Server.handle($item)

Function drain
	var $item : Object
	This.draining:=True
	While (This.queue.length>0)
		$item:=This.queue.shift()
		If ($item.stop#Null)
			This.shutdown()
			cs._Jobs.new().discardFolder($item.stop)
			$item.signal.trigger()
			KILL WORKER
		Else
			This.handle($item)
		End if
	End while
	This.draining:=False

Function handle($item : Object)
	var CLI_LastErrors : Collection
	var $jobs : cs._Jobs
	var $request; $result : Object
	var $previous : Text
	$request:=$item.request
	$jobs:=cs._Jobs.new()
	$previous:=Method called on error(ek local)
	CLI_LastErrors:=Null
	ON ERR CALL("_CaptureError"; ek local)
	If ($jobs.start($request))
		$result:=This.perform($request; $jobs)
	Else
		$result:=This.error("cancelled"; "The job was cancelled")
	End if
	If ($result=Null)
		$result:=This.error("server_died"; "The OCR controller failed")
		$result.error.details.errors:=CLI_LastErrors
	End if
	If ($request.temporary)
		$jobs.discard($request.path)
	End if
	$jobs.remove($request.jobId)
	If ($item.signal#Null)
		Use ($item.signal)
			$item.signal.result:=JSON Stringify($result)
		End use
		$item.signal.trigger()
	End if
	If ($item.callback#Null)
		// An error in the host's callback must not stop this queue.
		$result.jobId:=$request.jobId
		$item.callback.call(Null; $result)
	End if
	ON ERR CALL($previous; ek local)
	CLI_LastErrors:=Null

// MARK: - Requests

Function perform($request : Object; $jobs : cs._Jobs)->$result : Object
	var $frame; $reply : Object
	$result:=This.start($request; $jobs)
	If (Not($result.ok))
		return $result
	End if
	$jobs.setState($request.id; $request.generation; "busy"; This.worker.pid)
	This.sequence+=1
	$frame:=New object("protocol"; 1; "id"; This.sequence; "method"; $request.method; "input"; New object("path"; $request.path); "options"; $request.options; "output"; "json")
	This.send($frame)
	$reply:=This.receive($request; $jobs; $request.timeout)
	If (Not($reply.ok))
		This.kill()
		$jobs.setState($request.id; $request.generation; "dead"; 0)
		return $reply
	End if
	$reply:=$reply.value
	If (($reply.id=Null) | (Value type($reply.ok)#Is boolean))
		This.kill()
		$jobs.setState($request.id; $request.generation; "dead"; 0)
		return This.failure("server_died"; "The OCR server sent an invalid response")
	End if
	If ($reply.id#This.sequence)
		This.kill()
		$jobs.setState($request.id; $request.generation; "dead"; 0)
		return This.failure("server_died"; "The OCR server answered another request")
	End if
	$jobs.setState($request.id; $request.generation; "ready"; This.worker.pid)
	If ($reply.ok)
		$result:=New object("ok"; True; "value"; $reply.value)
	Else
		$result:=New object("ok"; False; "error"; $reply.error)
	End if

// Starts the server when needed and checks its first frame.
Function start($request : Object; $jobs : cs._Jobs)->$result : Object
	var $resolved; $command; $ready : Object
	var $arguments; $errors : Collection
	var CLI_LastErrors : Collection
	$result:=New object("ok"; True)
	If (This.worker#Null)
		If (Not(This.worker.terminated))
			return $result
		End if
	End if
	This._reset()
	$resolved:=cs._CLI.new("paddle-ocr"; $request.target).resolve()
	If (Not($resolved.ok))
		// Documented codes for the two ways a binary can be unavailable.
		return This.error(Choose($resolved.error.code="missing_executable"; "launch_failed"; "unsupported_target"); $resolved.error.message)
	End if
	$arguments:=New collection("serve"; "--protocol"; "stdio"; "--model"; $request.model; "--model-dir"; Folder("/RESOURCES").folder("models"); "--threads"; String($request.threads))
	$command:=cs._Process.new().command($resolved.file; $arguments)
	If (Not($command.ok))
		return This.error("launch_failed"; $command.error.message)
	End if
	$jobs.setState($request.id; $request.generation; "starting"; 0)
	This.currentDirectory:=$resolved.file.parent
	CLI_LastErrors:=Null
	This.worker:=4D.SystemWorker.new($command.command; This)
	$errors:=CLI_LastErrors
	CLI_LastErrors:=Null
	If (This.worker=Null)
		$jobs.setState($request.id; $request.generation; "dead"; 0)
		$result:=This.error("launch_failed"; "4D could not create the system worker")
		$result.error.details.errors:=$errors
		return $result
	End if
	$ready:=This.receive($request; $jobs; $request.startupTimeout)
	If ($ready.ok)
		If (($ready.value.event="ready") & ($ready.value.model=$request.model))
			return $result
		End if
		$ready:=This.failure("server_died"; "The OCR server did not announce the expected model")
	End if
	This.kill()
	$jobs.setState($request.id; $request.generation; "dead"; 0)
	$result:=$ready

Function send($frame : Object)
	var $blob : Blob
	CONVERT FROM TEXT(JSON Stringify($frame)+"\n"; "UTF-8"; $blob)
	This.worker.postMessage($blob)

// Next frame as {ok; value}, or why there is none.
Function receive($request : Object; $jobs : cs._Jobs; $seconds : Real)->$result : Object
	var $started : Integer
	var $payload : Variant
	var CLI_LastErrors : Collection
	CLI_LastErrors:=Null
	$started:=Milliseconds
	While (This.lines.length=0)
		Case of
			: (CLI_LastErrors#Null)
				// Never spin on a runtime error of this controller.
				$result:=This.failure("server_died"; "The OCR controller failed")
				$result.error.details.errors:=CLI_LastErrors
				return $result
			: ($jobs.cancelled($request))
				return This.error("cancelled"; "The job was cancelled")
			: (This.overflow)
				return This.failure("server_died"; "The OCR server exceeded the 64 MiB frame limit")
			: (This.worker.terminated)
				This.worker.wait(0.1)
				If (This.lines.length=0)
					return This.exited()
				End if
			: ((Milliseconds-$started)>($seconds*1000))
				return This.failure("timeout"; "The OCR server did not answer in time")
			Else
				This.worker.wait(0.01)
		End case
	End while
	$payload:=This.parse(This.lines.shift())
	If (Value type($payload)#Is object)
		return This.failure("server_died"; "The OCR server sent invalid JSON")
	End if
	If ((Value type($payload.protocol)#Is real) & (Value type($payload.protocol)#Is longint))
		return This.failure("server_died"; "The OCR server sent an invalid frame")
	End if
	If ($payload.protocol#1)
		return This.failure("server_died"; "The OCR server uses another protocol version")
	End if
	$result:=New object("ok"; True; "value"; $payload)

// A server that refuses to start explains itself with a structured error on
// stderr (model_missing, unsupported_target, ...): prefer that to server_died.
Function exited()->$result : Object
	var $line : Text
	var $payload : Variant
	For each ($line; Split string(This.diagnostics; "\n"; sk ignore empty strings))
		If (Position("{"; $line; *)=1)
			$payload:=This.parse($line)
			If (Value type($payload)=Is object)
				If (Value type($payload.error)=Is object)
					If (Value type($payload.error.code)=Is text)
						return New object("ok"; False; "error"; $payload.error)
					End if
				End if
			End if
		End if
	End for each
	$result:=This.failure("server_died"; "The OCR server exited unexpectedly")
	$result.error.details.exitCode:=This.worker.exitCode

Function shutdown
	var $started : Integer
	If (This.worker#Null)
		If (Not(This.worker.terminated))
			This.sequence+=1
			This.send(New object("protocol"; 1; "id"; This.sequence; "method"; "shutdown"))
			This.worker.closeInput()
			$started:=Milliseconds
			While (Not(This.worker.terminated) & ((Milliseconds-$started)<2000))
				This.worker.wait(0.02)
			End while
		End if
		This.kill()
	End if

Function kill
	If (This.worker#Null)
		If (Not(This.worker.terminated))
			This.worker.terminate()
		End if
	End if
	This.worker:=Null

// MARK: - Values

Function error($code : Text; $message : Text)->$result : Object
	$result:=New object("ok"; False; "error"; New object("code"; $code; "message"; $message; "details"; New object))

// An error of the server itself, with the end of its diagnostics (4 KiB).
Function failure($code : Text; $message : Text)->$result : Object
	$result:=This.error($code; $message)
	If (This.diagnostics#"")
		$result.error.details.stderr:=Substring(This.diagnostics; Length(This.diagnostics)-4095)
	End if

// JSON Parse without raising: Null for invalid text.
Function parse($text : Text)->$value : Variant
	var $previous : Text
	var CLI_LastErrors : Collection
	$previous:=Method called on error(ek local)
	CLI_LastErrors:=Null
	ON ERR CALL("_CaptureError"; ek local)
	$value:=JSON Parse($text)
	If (CLI_LastErrors#Null)
		$value:=Null
	End if
	ON ERR CALL($previous; ek local)
	CLI_LastErrors:=Null
