// Registry of OCR instances and their queued jobs, shared by all processes.
//
//   Storage.paddleocr.instances[id] =
//     {generation; state; pid; jobs: {jobId: {status; cancel}}}
//
// A job is "queued" until the instance's worker picks it up ("running") and is
// removed once its result was delivered. The worker process is named after the
// instance and its generation. terminate() moves to the next generation, so a
// request submitted later never lands in a worker that is about to end. That is
// also why messages are posted inside Use: registration and posting are atomic.

Function get instances()->$instances : Object
	If (Storage.paddleocr=Null)
		Use (Storage)
			If (Storage.paddleocr=Null)
				Storage.paddleocr:=New shared object("instances"; New shared object)
			End if
		End use
	End if
	$instances:=Storage.paddleocr.instances

Function workerName($id : Text; $generation : Integer)->$name : Text
	$name:="paddleocr_"+$id+"_"+String($generation)

Function submit($id : Text; $request : Object; $callback : Object)->$job : Object
	var $instances; $instance; $item : Object
	var $signal : 4D.Signal
	var $worker : Text
	var $inline : Boolean
	$request.id:=$id
	$request.jobId:=Lowercase(Generate UUID)
	If ($callback=Null)
		$signal:=New signal
	End if
	$instances:=This.instances
	Use ($instances)
		If ($instances[$id]=Null)
			$instances[$id]:=New shared object("generation"; 1; "state"; "idle"; "pid"; 0)
			// Separate step: an object that already holds another shared object
			// cannot join the registry's group.
			$instances[$id].jobs:=New shared object
		End if
		$instance:=$instances[$id]
		$request.generation:=$instance.generation
		$worker:=This.workerName($id; $request.generation)
		$instance.jobs[$request.jobId]:=New shared object("status"; "queued"; "cancel"; False)
		$job:=New object("ok"; True; "jobId"; $request.jobId; "worker"; $worker; "signal"; $signal)
		$item:=New object("request"; $request; "signal"; $signal; "callback"; $callback)
		$inline:=(Current process name=$worker) & ($callback=Null)
		If (Not($inline))
			CALL WORKER($worker; Formula(cs._Server.new().post($1)); $item)
		End if
	End use
	If ($inline)
		// Waiting for our own worker process would never end.
		cs._Server.new().runInline($item)
	End if

// Results travel as JSON Text because shared objects cannot hold plain ones.
Function wait($job : Object)->$result : Object
	While (Not($job.signal.wait(1)))
		If (Process number($job.worker)=0)
			If (Not($job.signal.signaled))
				This.remove($job.jobId)
				return New object("ok"; False; "error"; New object("code"; "server_died"; "message"; "The OCR worker process ended unexpectedly"; "details"; New object))
			End if
		End if
	End while
	$result:=JSON Parse($job.signal.result)

// Called by the worker; False when the job was cancelled while it waited.
Function start($request : Object)->$started : Boolean
	var $instances; $job : Object
	$started:=False
	$instances:=This.instances
	Use ($instances)
		$job:=$instances[$request.id].jobs[$request.jobId]
		If ($job#Null)
			If (Not($job.cancel))
				$job.status:="running"
				$started:=True
			End if
		End if
	End use

Function cancelled($request : Object)->$cancelled : Boolean
	var $job : Object
	$cancelled:=True
	$job:=This.instances[$request.id].jobs[$request.jobId]
	If ($job#Null)
		$cancelled:=$job.cancel
	End if

Function remove($jobId : Text)
	var $instances : Object
	var $id : Text
	$instances:=This.instances
	Use ($instances)
		For each ($id; $instances)
			If ($instances[$id].jobs[$jobId]#Null)
				OB REMOVE($instances[$id].jobs; $jobId)
			End if
		End for each
	End use

Function cancel($id : Text; $jobId : Text)->$cancelled : Boolean
	var $instances; $job : Object
	$cancelled:=False
	$instances:=This.instances
	Use ($instances)
		If ($instances[$id]#Null)
			$job:=$instances[$id].jobs[$jobId]
			If ($job#Null)
				If (($job.status="queued") & Not($job.cancel))
					$job.cancel:=True
					$cancelled:=True
				End if
			End if
		End if
	End use

// Only the current generation reports: a terminating worker must not overwrite
// the state of its successor.
Function setState($id : Text; $generation : Integer; $state : Text; $pid : Integer)
	var $instances : Object
	$instances:=This.instances
	Use ($instances)
		If ($instances[$id].generation=$generation)
			$instances[$id].state:=$state
			$instances[$id].pid:=$pid
		End if
	End use

Function status($id : Text)->$status : Object
	var $instances; $instance : Object
	var $jobId : Text
	$status:=New object("state"; "idle"; "pid"; 0; "queued"; 0)
	$instances:=This.instances
	Use ($instances)
		$instance:=$instances[$id]
		If ($instance#Null)
			$status.state:=$instance.state
			$status.pid:=$instance.pid
			For each ($jobId; $instance.jobs)
				If ($instance.jobs[$jobId].status="queued")
					$status.queued+=1
				End if
			End for each
		End if
	End use

// Cancels all jobs and stops the workers of $ids (Null: every instance), then
// waits up to $seconds. forced counts workers that did not finish in time.
Function terminate($ids : Collection; $seconds : Real)->$result : Object
	var $instances; $instance; $item : Object
	var $id; $jobId; $worker : Text
	var $stopping : Collection
	var $signal : 4D.Signal
	var $deadline; $cancelled; $forced : Integer
	$stopping:=New collection
	$cancelled:=0
	$forced:=0
	$instances:=This.instances
	Use ($instances)
		If ($ids=Null)
			$ids:=OB Keys($instances)
		End if
		For each ($id; $ids)
			$instance:=$instances[$id]
			If ($instance#Null)
				For each ($jobId; $instance.jobs)
					$instance.jobs[$jobId].cancel:=True
					$cancelled+=1
				End for each
				$worker:=This.workerName($id; $instance.generation)
				If (($instance.pid#0) | (Process number($worker)#0))
					$signal:=New signal
					$stopping.push(New object("id"; $id; "worker"; $worker; "signal"; $signal; "self"; Current process name=$worker))
					CALL WORKER($worker; Formula(cs._Server.new().post($1)); New object("stop"; $id; "signal"; $signal))
				End if
				$instance.generation+=1
				$instance.state:="idle"
				$instance.pid:=0
			End if
		End for each
	End use
	$deadline:=Milliseconds+($seconds*1000)
	For each ($item; $stopping)
		// From a callback the stop runs once that callback has returned.
		If (Not($item.self))
			If (Not($item.signal.wait(Choose($deadline>Milliseconds; ($deadline-Milliseconds)/1000; 0.01))))
				$forced+=1
				KILL WORKER($item.worker)
			End if
		End if
	End for each
	$result:=New object("ok"; True; "cancelled"; $cancelled; "forced"; $forced)

// MARK: - Temporary files

Function folder($id : Text)->$folder : 4D.Folder
	$folder:=Folder(Temporary folder; fk platform path).folder("paddleocr-4d").folder($id)
	If (Not($folder.exists))
		$folder.create()
	End if

Function discard($path : Text)
	var $file : 4D.File
	If (Is Windows)
		$file:=File($path; fk platform path)
	Else
		$file:=File($path; fk posix path)
	End if
	If ($file.exists)
		$file.delete()
	End if

Function discardFolder($id : Text)
	var $folder : 4D.Folder
	$folder:=Folder(Temporary folder; fk platform path).folder("paddleocr-4d").folder($id)
	If ($folder.exists)
		If ($folder.files().length=0)
			$folder.delete()
		End if
	End if
