//%attributes = {"invisible":true}
// Names the running phase for Host_error and, on stdout, for a run that hangs.
#DECLARE($phase : Text)
var HOST_Phase : Text
HOST_Phase:=$phase
LOG EVENT(Into system standard outputs; "host phase: "+$phase+"\n")
