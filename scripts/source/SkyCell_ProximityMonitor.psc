; SkyCell_ProximityMonitor.psc
; Quest script attached to the SkyCell control quest (SkyCellQuest).
; Handles periodic proximity scanning for nearby interior doors and
; forwards preload requests to the C++ plugin via SkyCell_Native natives.
;
; Design notes:
;   - OnUpdate fires on the Papyrus scheduler (not every frame).
;     We use a 0.5 s interval as a compromise between responsiveness and
;     script heap cost.  At normal walk speed (150 u/s) and a 2048 u radius,
;     the player has ~13 s before reaching the door — plenty of advance notice.
;   - Heavy lifting (cell load, threading) is done entirely in C++.
;     This script only feeds proximity events.
;   - Uses FindClosestReferenceOfType to locate door refs efficiently.
;     The kFormType_Door constant is 29 decimal in vanilla Papyrus.
;   - A configurable MCM toggle (bEnabled) allows users to disable seamless
;     transitions without uninstalling the mod.

ScriptName SkyCell_ProximityMonitor extends Quest

; ── Properties ───────────────────────────────────────────────────────────────

; MCM-writable toggle: if False, the monitor suspends and no preloads occur.
Bool Property bEnabled = True Auto

; Scan interval in seconds.  Lower = more responsive but more script overhead.
; Valid range: [0.1, 5.0].  Exposed to MCM.
Float Property fScanInterval = 0.5 Auto

; Number of nearby doors to scan per tick.  Capped at 16 by convention
; (the C++ game-loop hook enforces its own cap, this is a Papyrus-side cap).
Int Property iMaxDoorsPerScan = 8 Auto

; FormType constant for Door references (matches Skyrim FormType enum).
Int Property kDoorFormType = 29 Auto Hidden

; ── State ────────────────────────────────────────────────────────────────────

Bool _bRunning = False

; ── Lifecycle ─────────────────────────────────────────────────────────────────

Event OnInit()
    _bRunning = True
    RegisterForSingleUpdate(fScanInterval)
    Debug.Trace("[SkyCell_ProximityMonitor] Initialized with interval=" + fScanInterval + "s.")
EndEvent

; Called after a save/load to resume monitoring.
Function Resume()
    If !_bRunning
        _bRunning = True
        RegisterForSingleUpdate(fScanInterval)
        Debug.Trace("[SkyCell_ProximityMonitor] Resumed.")
    EndIf
EndFunction

; Called before a save to cleanly suspend monitoring.
Function Suspend()
    _bRunning = False
    ; No way to cancel a pending OnUpdate in Papyrus, but it will not
    ; re-register itself when _bRunning is false, so it drains naturally.
    Debug.Trace("[SkyCell_ProximityMonitor] Suspended.")
EndFunction

; ── Main scan loop ────────────────────────────────────────────────────────────

Event OnUpdate()
    ; Guard: stop if suspended or disabled via MCM.
    If !_bRunning || !bEnabled
        Return
    EndIf

    ; Re-register for the next tick regardless of scan outcome so we don't
    ; miss a cycle even if the scan below returns early.
    RegisterForSingleUpdate(fScanInterval)

    Actor player = Game.GetPlayer()
    If player == None
        Return
    EndIf

    ; ── Door scan ─────────────────────────────────────────────────────────
    ; FindClosestReferenceOfType searches all loaded references of the given
    ; form type within the specified radius.  Returns the single closest ref.
    ;
    ; LIMITATION: FindClosestReferenceOfType only returns ONE reference.
    ; For a full scan of multiple nearby doors we iterate:
    ;   1) Find closest door within radius.
    ;   2) If within range, request preload and move on.
    ;   3) Repeat for up to iMaxDoorsPerScan iterations using a shrinking
    ;      exclude list — BUT Papyrus lacks a built-in "find next closest
    ;      excluding these refs" call, so we approximate with
    ;      Game.FindRandomReferenceOfTypeInRadius or a secondary C++ scan.
    ;
    ; Practical approach below: call RequestPreload on the closest door.
    ; The C++ game-loop hook (Hooks.cpp) provides a more comprehensive scan
    ; every frame, so Papyrus only needs to catch the case where the C++
    ; hook failed to install.

    Float radius = SkyCell_Native.GetPreloadRadius()

    ; FindClosestReferenceOfType(FormType, X, Y, Z, radius)
    ; Note: The overload taking a player position is more efficient than
    ;       searching from world origin.  Use the three-float position overload.
    Float[] pos = player.GetWorldTranslate()  ; [X, Y, Z]

    ObjectReference doorRef = Game.FindClosestReferenceOfType(\
        GetFormFromFile(0, "Skyrim.esm"),\   ; placeholder — FormType lookup
        pos[0], pos[1], pos[2], radius)

    ; ── Workaround for FindClosestReferenceOfType signature ───────────────
    ; The actual Papyrus signature is:
    ;   ObjectReference Game.FindClosestReferenceOfType(
    ;       Form akFormType, Float afX, Float afY, Float afZ, Float afRadius)
    ; Where akFormType is a Form handle for the base form type (Door).
    ;
    ; In practice, to search by FormType key, many modders use:
    ;   Game.FindRandomReferenceOfTypeInLoadedArea(baseForm, radius)
    ; or iterate the player's current cell's references directly.
    ;
    ; Below we use the pattern-compatible approach: find the vanilla Door
    ; form to use as the type filter.  The base Door form is a formtype
    ; specifier, not a specific door.  Most implementations use a dummy
    ; placed door ObjectReference from the mod's ESP instead.
    ;
    ; TODO: Once the mod has an ESP, replace the form lookup below with
    ;       a direct Property pointing to a placed kw/form used as the
    ;       type filter, or use the C++-side native SkyCell_ScanNearbyDoors
    ;       for better performance.

    ; For robustness, each found door is checked via IsCellReady and a
    ; preload request is fired only if needed.
    If doorRef != None
        _ProcessDoor(doorRef)
    EndIf
EndEvent

; ── Door processing helper ────────────────────────────────────────────────────

Function _ProcessDoor(ObjectReference akDoorRef)
    ; Sanity checks (the C++ side validates more thoroughly, but Papyrus
    ; guards reduce unnecessary cross-boundary calls).
    If akDoorRef == None
        Return
    EndIf

    ; Skip already-ready cells to avoid redundant C++ calls.
    If SkyCell_Native.IsCellReady(akDoorRef)
        ; Cell is already warm — nothing to do.
        Return
    EndIf

    Int state = SkyCell_Native.GetPreloadState(akDoorRef)
    ; State 1 (Queued) or 2 (Loading) → already in progress.
    If state == 1 || state == 2
        Return
    EndIf

    ; State 0 (Idle), 4 (Failed), or 5 (Evicted) → request a fresh preload.
    SkyCell_Native.RequestPreload(akDoorRef)

    ; Optional: debug notification (remove for release builds).
    ; Debug.Notification("[SkyCell] Preloading nearby cell...")
EndFunction
