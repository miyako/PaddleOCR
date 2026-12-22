// Offline OCR through one persistent paddle-ocr process per instance.
//
// Every instance owns a 4D worker process (see _Server) which runs its requests
// one at a time, in submission order. Methods never throw for bad input: they
// return {ok: False; error: {code; message; details}}.

property model : Text
property target : Text
property threads : Integer
property timeout : Real
property startupTimeout : Real
property options : Object
property _id : Text
property _invalid : Object

Class constructor($model : Variant; $options : Variant)
	var $settings : Object
	var $name : Text
	This.model:="small"
	This.target:=Choose(Is Windows; "Windows-x64"; "macOS-universal")
	This.threads:=0
	This.timeout:=120
	This.startupTimeout:=30
	This.options:=New object
	This._id:=Lowercase(Generate UUID)
	This._invalid:=Null
	If ((Value type($model)#Is undefined) & (Value type($model)#Is null))
		If (Value type($model)=Is text)
			This.model:=$model
		Else
			This.model:=""
		End if
	End if
	If (New collection("tiny"; "small"; "medium").indexOf(This.model)<0)
		This._invalid:=This._error("invalid_options"; "model must be tiny, small or medium"; "model")
	End if
	$settings:=New object
	If ((Value type($options)#Is undefined) & (Value type($options)#Is null))
		If (Value type($options)=Is object)
			$settings:=OB Copy($options)
		Else
			This._invalid:=This._error("invalid_options"; "options must be an Object"; "options")
		End if
	End if
	For each ($name; $settings)
		Case of
			: ($name="target")
				If (Value type($settings.target)=Is text)
					This.target:=$settings.target
				Else
					This._invalid:=This._error("invalid_options"; "target must be Text"; $name)
				End if
			: ($name="threads")
				If (This._number($settings.threads; 0; 64; True))
					This.threads:=$settings.threads
				Else
					This._invalid:=This._error("invalid_options"; "threads must be an integer from 0 to 64"; $name)
				End if
			: (($name="timeout") | ($name="startupTimeout"))
				If (This._number($settings[$name]; 0.001; 86400; False))
					This[$name]:=$settings[$name]
				Else
					This._invalid:=This._error("invalid_options"; $name+" must be a number of seconds"; $name)
				End if
			Else
				This.options[$name]:=$settings[$name]
		End case
	End for each

// MARK: - Synchronous

Function recognizeFile($file : Variant; $options : Variant)->$result : Object
	$result:=This._wait(This._submit("ocr"; This._fromFile($file); $options; Null))

Function detectFile($file : Variant; $options : Variant)->$result : Object
	$result:=This._wait(This._submit("detect"; This._fromFile($file); $options; Null))

// One already cropped line of text; detection is skipped.
Function recognizeLine($file : Variant; $options : Variant)->$result : Object
	$result:=This._wait(This._submit("recognize"; This._fromFile($file); $options; Null))

Function recognizeBlob($blob : Variant; $name : Variant; $options : Variant)->$result : Object
	$result:=This._wait(This._submit("ocr"; This._fromBlob($blob; $name); $options; Null))

Function recognizePicture($picture : Picture; $options : Variant)->$result : Object
	var $blob : Blob
	If (Picture size($picture)=0)
		return This._error("invalid_options"; "picture is empty"; "picture")
	End if
	PICTURE TO BLOB($picture; $blob; ".png")
	If (BLOB size($blob)=0)
		return This._error("io_failed"; "The picture could not be converted to PNG"; "picture")
	End if
	$result:=This.recognizeBlob($blob; "picture.png"; $options)

// All files are queued at once. ok is True when the batch ran; each entry of
// value.results is the recognizeFile result of the file at the same position.
Function recognizeBatch($files : Variant; $options : Variant)->$result : Object
	var $jobs; $results : Collection
	var $file : Variant
	var $job; $one : Object
	var $failed : Integer
	If (Value type($files)#Is collection)
		return This._error("invalid_options"; "files must be a Collection of File"; "files")
	End if
	If (This._invalid#Null)
		return OB Copy(This._invalid)
	End if
	$jobs:=New collection
	For each ($file; $files)
		$jobs.push(This._submit("ocr"; This._fromFile($file); $options; Null))
	End for each
	$results:=New collection
	$failed:=0
	For each ($job; $jobs)
		$one:=This._wait($job)
		$results.push($one)
		If (Not($one.ok))
			$failed+=1
		End if
	End for each
	$result:=New object("ok"; True; "value"; New object("results"; $results; "succeeded"; $results.length-$failed; "failed"; $failed))

// MARK: - Asynchronous

// Returns {ok: True; jobId} once queued. $callback then runs exactly once, in
// this instance's worker process, with the synchronous result plus jobId.
Function recognizeAsync($file : Variant; $options : Variant; $callback : Variant)->$job : Object
	$job:=This._async(This._fromFile($file); $options; $callback)

Function recognizeBlobAsync($blob : Variant; $name : Variant; $options : Variant; $callback : Variant)->$job : Object
	$job:=This._async(This._fromBlob($blob; $name); $options; $callback)

// True when a still queued job was cancelled; its callback then reports
// "cancelled". A running inference is not interrupted: use terminate().
Function cancel($jobId : Variant)->$cancelled : Boolean
	$cancelled:=False
	If (Value type($jobId)=Is text)
		$cancelled:=cs._Jobs.new().cancel(This._id; $jobId)
	End if

// MARK: - Lifecycle and information

// {state; model; pid; queued}. state is idle, starting, ready, busy,
// terminating or dead; pid is 0 without a running server.
Function status()->$status : Object
	$status:=cs._Jobs.new().status(This._id)
	$status.model:=This.model

// Stops this instance's server and cancels its jobs. Safe before first use and
// repeatedly; the next request starts a new server.
Function terminate($seconds : Variant)->$result : Object
	$result:=cs._Jobs.new().terminate(New collection(This._id); This._seconds($seconds))

// Stops the servers of every instance, for a host's On Exit method.
Function terminateAll($seconds : Variant)->$result : Object
	$result:=cs._Jobs.new().terminate(Null; This._seconds($seconds))

Function version()->$result : Object
	$result:=This._decode(cs._CLI.new("paddle-ocr"; This.target).execute(New collection("--version")); "version")

Function capabilities()->$result : Object
	$result:=This._decode(cs._CLI.new("paddle-ocr"; This.target).execute(New collection("--capabilities"; "--model-dir"; Folder("/RESOURCES").folder("models"))); "value")
	If ($result.ok)
		$result.value:=$result.value.value
	End if

// MARK: - Internal

Function _error($code : Text; $message : Text; $field : Text)->$result : Object
	$result:=New object("ok"; False; "error"; New object("code"; $code; "message"; $message; "details"; New object))
	If ($field#"")
		$result.error.details.field:=$field
	End if

Function _number($value : Variant; $minimum : Real; $maximum : Real; $integer : Boolean)->$valid : Boolean
	$valid:=False
	If ((Value type($value)=Is real) | (Value type($value)=Is longint))
		$valid:=($value>=$minimum) & ($value<=$maximum)
		If ($integer)
			$valid:=$valid & (Int($value)=$value)
		End if
	End if

Function _seconds($value : Variant)->$seconds : Real
	$seconds:=10
	If (This._number($value; 0; 3600; False))
		$seconds:=$value
	End if

// A source is {ok; path; temporary} or an error result.
Function _fromFile($file : Variant)->$source : Object
	var $physical : 4D.File
	If (Value type($file)#Is object)
		return This._error("invalid_options"; "file must be a File"; "file")
	End if
	If (Not(OB Instance of($file; 4D.File)))
		return This._error("invalid_options"; "file must be a File"; "file")
	End if
	If (Not($file.exists))
		return This._error("io_failed"; "The file does not exist"; "file")
	End if
	$physical:=File($file.platformPath; fk platform path)
	$source:=New object("ok"; True; "path"; Choose(Is Windows; $physical.platformPath; $physical.path); "temporary"; False)

Function _fromBlob($blob : Variant; $name : Variant)->$source : Object
	var $content : Blob
	var $extension : Text
	var $parts : Collection
	var $file : 4D.File
	Case of
		: (Value type($blob)=Is BLOB)
			$content:=$blob
		: (Value type($blob)=Is object)
			If (Not(OB Instance of($blob; 4D.Blob)))
				return This._error("invalid_options"; "blob must be a Blob"; "blob")
			End if
			$content:=$blob
		Else
			return This._error("invalid_options"; "blob must be a Blob"; "blob")
	End case
	If (BLOB size($content)=0)
		return This._error("invalid_options"; "blob is empty"; "blob")
	End if
	If (This._invalid#Null)
		return OB Copy(This._invalid)
	End if
	// The name only contributes a harmless extension: the format is detected
	// from the content.
	$extension:="img"
	If (Value type($name)=Is text)
		$parts:=Split string($name; ".")
		If ($parts.length>1)
			If (Match regex("^[A-Za-z0-9]{1,8}$"; $parts[$parts.length-1]))
				$extension:=$parts[$parts.length-1]
			End if
		End if
	End if
	$file:=cs._Jobs.new().folder(This._id).file(Generate UUID+"."+$extension)
	$file.create()
	$file.setContent($content)
	$source:=New object("ok"; True; "path"; Choose(Is Windows; $file.platformPath; $file.path); "temporary"; True)

Function _applies($name : Text; $method : Text)->$applies : Boolean
	Case of
		: ($method="detect")
			$applies:=(Position("det"; $name; *)=1)
		: ($method="recognize")
			$applies:=(Position("det"; $name; *)#1)
		Else
			$applies:=True
	End case

// Queues a request. The returned job holds a Signal when the caller waits.
Function _submit($method : Text; $source : Object; $options : Variant; $callback : Object)->$job : Object
	var $request; $merged : Object
	var $name : Text
	If (This._invalid#Null)
		$job:=OB Copy(This._invalid)
	Else
		If ($source.ok)
			$job:=New object("ok"; True)
		Else
			$job:=$source
		End if
	End if
	$merged:=New object
	If ($job.ok)
		// Instance defaults that a method does not use are dropped; an option
		// passed to the call itself is always forwarded, so the CLI rejects it.
		For each ($name; This.options)
			If (This._applies($name; $method))
				$merged[$name]:=This.options[$name]
			End if
		End for each
		If ((Value type($options)#Is undefined) & (Value type($options)#Is null))
			If (Value type($options)=Is object)
				For each ($name; $options)
					$merged[$name]:=$options[$name]
				End for each
			Else
				$job:=This._error("invalid_options"; "options must be an Object"; "options")
			End if
		End if
	End if
	If ($job.ok)
		$request:=New object("method"; $method; "path"; $source.path; "temporary"; $source.temporary; "timeout"; This.timeout; "startupTimeout"; This.startupTimeout; "model"; This.model; "threads"; This.threads; "target"; This.target)
		If ($merged.timeout#Null)
			If (This._number($merged.timeout; 0.001; 86400; False))
				$request.timeout:=$merged.timeout
			Else
				$job:=This._error("invalid_options"; "timeout must be a number of seconds"; "timeout")
			End if
			OB REMOVE($merged; "timeout")
		End if
		$request.options:=$merged
	End if
	If ($job.ok)
		$job:=cs._Jobs.new().submit(This._id; $request; $callback)
	Else
		If (Bool($source.temporary))
			cs._Jobs.new().discard($source.path)
		End if
	End if

Function _wait($job : Object)->$result : Object
	If (Not($job.ok))
		return $job
	End if
	$result:=cs._Jobs.new().wait($job)

Function _async($source : Object; $options : Variant; $callback : Variant)->$job : Object
	var $valid : Boolean
	$valid:=False
	If (Value type($callback)=Is object)
		$valid:=OB Instance of($callback; 4D.Function)
	End if
	If (Not($valid))
		If (Bool($source.temporary))
			cs._Jobs.new().discard($source.path)
		End if
		return This._error("invalid_options"; "callback must be a Formula"; "callback")
	End if
	$job:=This._submit("ocr"; $source; $options; $callback)
	If ($job.ok)
		$job:=New object("ok"; True; "jobId"; $job.jobId)
	End if

// Decodes a one-shot CLI envelope; $field must be present in it.
Function _decode($result : Object; $field : Text)->$decoded : Object
	var $payload : Variant
	If (Not($result.ok))
		return $result
	End if
	$payload:=cs._Server.new().parse($result.stdout)
	If (Value type($payload)#Is object)
		$result.ok:=False
		$result.error:=New object("code"; "invalid_protocol"; "message"; "CLI response must be a JSON object")
		return $result
	End if
	If ((Value type($payload.protocol)#Is real) & (Value type($payload.protocol)#Is longint))
		$result.ok:=False
		$result.error:=New object("code"; "invalid_protocol"; "message"; "Unsupported CLI protocol version")
		return $result
	End if
	If (($payload.protocol#1) | ($payload[$field]=Null))
		$result.ok:=False
		$result.error:=New object("code"; "invalid_protocol"; "message"; "Unsupported CLI protocol version")
		return $result
	End if
	$result.value:=$payload
	$decoded:=$result
