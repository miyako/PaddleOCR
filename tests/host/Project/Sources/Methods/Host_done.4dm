//%attributes = {"invisible":true}
// OCR callback: runs in the component's worker process. Records the order and
// how many times each tagged callback ran.
#DECLARE($tag : Text; $result : Object)
Use (Storage.host)
	Storage.host.calls.push(New shared object("tag"; $tag; "jobId"; String($result.jobId); "ok"; Bool($result.ok); "code"; String($result.error.code); "text"; String($result.value.text)))
End use
