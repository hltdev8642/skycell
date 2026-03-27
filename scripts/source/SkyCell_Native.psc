; SkyCell_Native.psc
; This is the Papyrus script class that binds to the C++ native functions
; registered under the name "SkyCell_Native" in PapyrusFunctions.cpp.
; It has NO implementation body — the natives are provided by SkyCell.dll.
;
; Compile with:
;   PapyrusCompiler.exe SkyCell_Native.psc -f="TESV_Papyrus_Flags.flg" \
;       -i="." -o="../../Data/Scripts"
;
; Every function here must exactly match the C++ RegisterFunction calls
; (name, parameter types, return type) or the VM will log a binding error.

ScriptName SkyCell_Native Hidden

; ── Preload requests ────────────────────────────────────────────────────────

; Request that the cell behind akDoorRef is preloaded.
; Call this when the player is within the detect radius of the door.
Function RequestPreload(ObjectReference akDoorRef) Global Native

; Returns True if the cell behind akDoorRef is fully preloaded and the
; loading screen can be skipped.
Bool Function IsCellReady(ObjectReference akDoorRef) Global Native

; ── State query ─────────────────────────────────────────────────────────────

; Returns the integer preload state of the cell behind akDoorRef.
;   0 = Idle (not tracked)
;   1 = Queued
;   2 = Loading
;   3 = Ready      ← safe to suppress loading screen
;   4 = Failed     ← will use normal loading screen
;   5 = Evicted
Int Function GetPreloadState(ObjectReference akDoorRef) Global Native

; ── Configuration ────────────────────────────────────────────────────────────

; Get/set the proximity radius in game units at which a door triggers a
; preload request.  Default: 2048.0 units.
Float Function GetPreloadRadius() Global Native
Function      SetPreloadRadius(Float afRadius) Global Native

; Get/set the maximum number of cells that can be held in the READY state
; simultaneously.  Default: 3.
Int  Function GetMaxReadyCells() Global Native
Function      SetMaxReadyCells(Int aiMax) Global Native
