' Starts the ARROW server and opens the dashboard
Option Explicit
Dim sh, fso, dir, cmd, ok
Set sh = CreateObject("WScript.Shell")
Set fso = CreateObject("Scripting.FileSystemObject")
dir = fso.GetParentFolderName(WScript.ScriptFullName)
sh.CurrentDirectory = dir
cmd = """" & dir & "\arrow_server.py"""
ok = False
On Error Resume Next
sh.Run "pythonw " & cmd, 0, False
If Err.Number = 0 Then ok = True
Err.Clear
If Not ok Then
  sh.Run "pyw -3 " & cmd, 0, False
  If Err.Number = 0 Then ok = True
  Err.Clear
End If
On Error GoTo 0
If Not ok Then
  MsgBox "Python was not found. Install Python from python.org (tick 'Add to PATH'), then run:" & vbCrLf & _
         "pip install ultralytics requests", vbExclamation, "ARROW"
  WScript.Quit 1
End If
If WScript.Arguments.Count = 0 Then
  WScript.Sleep 1500
  sh.Run "http://localhost:8100/", 1, False
  WScript.Sleep 700
  sh.Run "http://localhost:8100/phone", 1, False
End If
