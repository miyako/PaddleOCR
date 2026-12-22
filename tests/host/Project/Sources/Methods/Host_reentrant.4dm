//%attributes = {"invisible":true}
// A callback may itself use the instance synchronously.
#DECLARE($ocr : Object; $file : 4D.File; $result : Object)
Host_done("outer"; $result)
$result:=$ocr.recognizeFile($file)
$result.jobId:=""
Host_done("inner"; $result)
