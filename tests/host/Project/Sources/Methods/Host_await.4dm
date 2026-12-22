//%attributes = {"invisible":true}
// Waits (finite) until $count callbacks ran, then briefly for an extra one.
#DECLARE($count : Integer; $seconds : Integer)->$calls : Collection
var $started : Integer
$started:=Milliseconds
While ((Storage.host.calls.length<$count) & ((Milliseconds-$started)<($seconds*1000)))
	DELAY PROCESS(Current process; 3)
End while
DELAY PROCESS(Current process; 12)
$calls:=Storage.host.calls.copy()
Use (Storage.host)
	Storage.host.calls:=New shared collection
End use
