; SkyCell_PlayerAlias.psc
; ReferenceAlias script attached to the PlayerREF alias in SkyCellQuest.
; Receives player-state events (location change, cell attach/detach, menu open)
; and forwards relevant information to the proximity monitor and C++ plugin.
;
; Quest alias setup (in the ESP via CK):
;   Quest:  SkyCellQuest  (Start Game Enabled, RunOnce = false)
;   Alias:  PlayerAlias   (Player alias, no specific ref required)
;   Script: SkyCell_PlayerAlias

ScriptName SkyCell_PlayerAlias extends ReferenceAlias

; ── Properties ───────────────────────────────────────────────────────────────

; Reference to the quest script for calling Resume/Suspend.
SkyCell_ProximityMonitor Property Monitor Auto

; ── Location/Cell change events ───────────────────────────────────────────────

; Fires when the player moves to a new location keyword group.
; Useful for detecting worldspace changes where preloads should be flushed.
Event OnLocationChange(Location akOldLoc, Location akNewLoc)
    ; If the player entered an interior (no outdoor location), suspend
    ; exterior scanning — interiors typically don't have many teleport doors
    ; other than the exit, which we still want to monitor.
    ;
    ; For now, we let the proximity monitor continue regardless of location
    ; type. The radius filter naturally limits irrelevant preloads.
    ; No action needed here beyond a trace for debugging.
    Debug.Trace("[SkyCell_PlayerAlias] Location change: " \
        + (akOldLoc as String) + " -> " + (akNewLoc as String))
EndEvent

; Fires when the player's parent cell changes (interior ↔ exterior, etc.).
; This is the reliable indicator that a cell transition just completed.
Event OnCellAttach()
    ; Player has fully loaded into a new cell.
    ; The transition is done; if we were doing a seamless transition, the
    ; C++ hook has already cleared its state via OnTransitionEnd.
    ; Resume the proximity monitor if it was paused.
    If Monitor != None
        Monitor.Resume()
    EndIf
    Debug.Trace("[SkyCell_PlayerAlias] OnCellAttach — player in new cell.")
EndEvent

Event OnCellDetach()
    ; Player is leaving their current cell.  Suspend to avoid scan-during-
    ; transition artifacts.
    If Monitor != None
        Monitor.Suspend()
    EndIf
    Debug.Trace("[SkyCell_PlayerAlias] OnCellDetach — player leaving cell.")
EndEvent

; ── Menu events ───────────────────────────────────────────────────────────────
; Suspend scanning while certain menus are open to avoid wasted work.

Event OnMenuOpen(String asMenuName)
    If asMenuName == "InventoryMenu" \
    || asMenuName == "ContainerMenu" \
    || asMenuName == "DialogueMenu" \
    || asMenuName == "FavoritesMenu"
        ; Player is occupied — suspend proximity monitor to save script time.
        If Monitor != None
            Monitor.Suspend()
        EndIf
    EndIf
EndEvent

Event OnMenuClose(String asMenuName)
    If asMenuName == "InventoryMenu" \
    || asMenuName == "ContainerMenu" \
    || asMenuName == "DialogueMenu" \
    || asMenuName == "FavoritesMenu"
        If Monitor != None
            Monitor.Resume()
        EndIf
    EndIf
EndEvent

; ── Initial registration ──────────────────────────────────────────────────────

Event OnInit()
    RegisterForAllMenuOpenCloseEvents()
    Debug.Trace("[SkyCell_PlayerAlias] Initialized — monitoring player events.")
EndEvent

; Persist registration across saves.
Event OnPlayerLoadGame()
    RegisterForAllMenuOpenCloseEvents()
    If Monitor != None
        Monitor.Resume()
    EndIf
    Debug.Trace("[SkyCell_PlayerAlias] Post-load registration refreshed.")
EndEvent
