# SkyCell — Seamless Cell Transition System
## Technical Architecture Document

---

## 1. Overview

SkyCell intercepts Skyrim SE's cell-transition pipeline to eliminate visible loading screens.
The system works in three cooperative layers:

```
┌──────────────────────────────────────────────────────────────────────┐
│  PAPYRUS LAYER  (proximity detection, MCM config, player events)     │
│   SkyCell_ProximityMonitor.psc  ←→  SkyCell_PlayerAlias.psc         │
└─────────────────────────┬────────────────────────────────────────────┘
                          │ SKSE native calls (RegisterForUpdate, etc.)
┌─────────────────────────▼────────────────────────────────────────────┐
│  C++ SKSE64 PLUGIN LAYER  (CommonLibSSE-NG)                          │
│                                                                      │
│  main.cpp ──► PapyrusFunctions  (native Papyrus bindings)            │
│           ──► Hooks             (engine function intercepts)         │
│           ──► CellPreloadManager (async queue, state machine)        │
└─────────────────────────┬────────────────────────────────────────────┘
                          │ REL::Relocation hooks into engine
┌─────────────────────────▼────────────────────────────────────────────┐
│  CREATION ENGINE LAYER                                               │
│  BGSCellPreloader  TESObjectCELL  PlayerCharacter  UIMessageQueue    │
└──────────────────────────────────────────────────────────────────────┘
```

---

## 2. Creation Engine Systems Relevant to Cell Loading

### 2.1 Exterior Cell Streaming
Exterior cells use a grid-streaming model. BGSTerrainManager and BGSCellPreloader
cooperate to keep a NxN grid of cells (default 5×5) attached around the player.

- **BGSCellPreloader** (`RE::BGSCellPreloader`) — queues exterior cells for async load.
  Singleton accessible at runtime. We extend its behavior to accept interior cells.
- **TESWorldSpace** (`RE::TESWorldSpace`) — contains the exterior cell grid map
  (cellMap: `std::map<std::pair<int16_t,int16_t>, TESObjectCELL*>`).
- **Cell coordinates**: exterior cells identified by (X, Y) grid coords.
  Player's current cell coords obtained from `PlayerCharacter::GetCurrentCell()`.

Exterior→exterior transitions at the loaded-cell boundary produce a brief stutter
but generally no loading screen (the engine handles this natively). The loading
screen for exterior travel occurs only during:
  a) Fast travel
  b) Interior→exterior return
  c) Crossing worldspace boundaries (rare)

### 2.2 Interior Cell Loading
Interior cells are **not streamed** — they load completely on demand.
The transition sequence when activating an interior door:

```
PlayerCharacter::ActivatePickRef()
  └─► TESObjectDOOR::Activate()
        └─► PlayerCharacter::RequestTeleport() or TeleportMode path
              └─► BSWin32SystemUtility or TaskletManagerSingleton
                    └─► TESObjectCELL::LoadCell() / BGSLoadGameBuffer
                          └─► UIMessageQueue::AddMessage("LoadingMenu", kShow)
                                └─► LoadingMenu pushed to UI stack
                                      (render loop spins here)
                                        └─► Player position set to dest door
                                              └─► LoadingMenu popped
```

**Key hook targets:**
| Function | Purpose | Hook Strategy |
|---|---|---|
| `UIMessageQueue::AddMessage` | Gate loading screen display | Call hook — skip if cell ready |
| `TESObjectDOOR::Activate` | Detect transition, trigger preload | Call hook, capture dest cell |
| `BGSCellPreloader::PreloadCell` | Extend to interior cells | vfunc or call hook |
| `PlayerCharacter::MoveToCell`/`RequestTeleport` | Perform instant teleport | Detour for seamless path |
| Game main loop (`Main::Update`) | Per-frame proximity scan | Call hook on update tick |

### 2.3 The Loading Menu (`LoadingMenu`)
- Class: `RE::LoadingMenu` (inherits `RE::IMenu`)
- Pushed/popped via `RE::UIMessageQueue`
- Menu name string: `"LoadingMenu"` (BSFixedString)
- Suppression: intercept `UIMessageQueue::AddMessage` and short-circuit when
  target cell is READY in our preload map.

### 2.4 BGSCellPreloader Extension Strategy
BGSCellPreloader natively only handles exterior cells. For interiors:
1. We maintain our own `CellPreloadManager` alongside it.
2. When we want to preload an interior cell, we call the cell's prepare/load
   functions (need offsets — see §5) on a worker thread, OR schedule preparatory
   work (NIF/texture streaming) across multiple frames on the main thread to
   amortize the cost and avoid hitching.

---

## 3. CellPreloadManager — State Machine

Each tracked cell goes through these states:

```
  IDLE
   │  RequestPreload(cell*)
   ▼
  QUEUED ──────────────────────────────────────────────► EVICTED
   │  Worker picks up entry                              (LRU eviction)
   ▼
  LOADING
   │  Engine cell-load functions return
   ├──[success]──► READY
   └──[failure]──► FAILED
                    │
                    ▼
                  (fallback: normal loading screen shown)
```

**READY** cells are held in memory until:
- Player enters them (normal outcome), or
- Player moves far enough away (LRU eviction triggers unload), or
- A configurable timeout (default 120 s) elapses.

---

## 4. Papyrus Proximity Detection

Two Papyrus scripts handle the player-side detection:

### SkyCell_PlayerAlias.psc (quest alias on PlayerREF)
- Receives `OnLocationChange`, `OnCellAttach`, `OnCellDetach`
- Forwards cell-state changes to the C++ plugin via native calls

### SkyCell_ProximityMonitor.psc (quest script)
- Registers `OnUpdate` (interval = 0.5 s by default, configurable via MCM)
- Calls `Game.FindClosestReferenceOfType(kDoor, ...)` in a radius around the player
  **OR** calls the C++ native `SkyCell_ScanNearbyDoors()` which is faster
- For each candidate door within `fPreloadRadius` units (default 2000), calls
  `SkyCell_RequestPreload(doorRef)` native function to enqueue the target cell.

**Why split between Papyrus and C++?**
Papyrus `OnUpdate` is adequate for coarse-grained proximity (0.5 s tick is fine
for a 2000-unit detect radius at normal walking speed ~150 u/s → ~8 s advance notice).
The C++ side does the actual cell loading work because Papyrus cannot call engine
cell-load functions and cannot run on background threads.

---

## 5. Address Library / Reverse Engineering Requirements

All offsets below are **TARGET offsets** that must be confirmed against
Skyrim SE version 1.6.x (AE) or 1.5.97 (SE). Use:
- [CommonLibSSE-NG](https://github.com/CharmedBaryon/CommonLibSSE-NG) address IDs
- [SKSE Address Library](https://www.nexusmods.com/skyrimspecialedition/mods/32444)
- IDA Pro / Ghidra with the SKSE address library plugin for symbol resolution

| Symbol | Known Address Library ID | Notes |
|---|---|---|
| `UIMessageQueue::AddMessage` | ID 13790 (SE 1.5.97) | Signature: `void(BSFixedString&, UI_MESSAGE_TYPE, IUIMessageData*)` |
| `TESObjectDOOR::Activate` | *needs research* | Virtual function on TESObjectDOOR vtable, slot ~0x40 |
| `BGSCellPreloader::GetSingleton` | ID 514139 pointer (SE) | Returns `BGSCellPreloader*` |
| `TESObjectCELL::LoadCell` | *needs research* | Called during interior transition |
| `PlayerCharacter::RequestTeleport` | *needs research* | Initiates cell transition |
| `Main::Update` (game loop tick) | ID 35551 (SE) | Hook call at `+0x9D` for update |

> **Research methodology**: In IDA/Ghidra, search xrefs from the string
> `"LoadingMenu"` to find `UIMessageQueue::AddMessage` call sites. Trace
> back from there to find `PlayerCharacter::RequestTeleport` and the
> door activation path.

---

## 6. Memory Management & Safety

### 6.1 Cell Reference Counting
Skyrim uses reference counting for cell attachment (`TESObjectCELL::loadCount`).
When we preload a cell, we must increment the ref count to prevent the GC from
unloading it. When we evict a preloaded cell, we must correctly decrement.

Incorrect ref-count manipulation → crashes or memory leaks (the two worst
outcomes, both of which we explicitly handle via try/catch and assertion guards).

### 6.2 Preload Queue Limits
- Max preloaded interior cells in memory simultaneously: **configurable, default 3**
- LRU eviction when limit exceeded
- Each interior cell can be 50–200 MB of loaded geometry/textures; limit accordingly
  based on the user's VRAM + system RAM.

### 6.3 Thread Safety
The `CellPreloadManager` uses `std::shared_mutex` for its state map.
All engine function calls (cell load/unload) MUST happen on the **main thread**
because the Creation Engine is not thread-safe for game-logic operations.

Worker threads handle:
- File I/O pre-warming (reading .bsa data without calling engine functions)
- Queue management and state transitions
- Scheduling decisions

Main thread handles:
- All actual `TESObjectCELL` manipulation
- `RE::TaskPool` or SKSE's `GetTaskInterface()` is used to dispatch work
  back to the main thread from workers.

### 6.4 Save Corruption Risks
- **Never** modify cell load state during a save operation.
  Hook `SKSESerializationInterface` save/load events and pause the preload
  queue during the save window.
- Preloaded cells that are not the player's current cell must NOT persist
  to the save file as "current cell." The engine handles this correctly as long
  as we do not modify `PlayerCharacter::currentCell` prematurely.
- On save load, flush the entire preload queue and restart detection.

---

## 7. Graceful Fallback Design

The system never crashes in lieu of a loading screen. Decision tree at transition time:

```
Player activates door
        │
        ▼
Is target cell READY in preload map?
  ├─[YES]─► Suppress LoadingMenu, perform instant teleport
  └─[NO]──► Is cell LOADING?
              ├─[YES, < 100ms remain estimate]─► Brief spin-wait on main thread
              │                                   (blocks < 1 frame at 60fps)
              └─[NO / timeout]─────────────────► Allow normal loading screen
                                                  (vanilla behavior, zero crash risk)
```

The fallback path restores all normal engine behavior perfectly because we have
not destructively overwritten any engine state — we only hook (non-destructively
intercept) the loading pipeline.

---

## 8. Compatibility Considerations

### Load Order
- Should be early in load order (near top of SKSE plugin load) to ensure hooks
  are in place before other mods that might also hook door activation.
- No ESP/ESM required for core functionality (hooks + Papyrus scripts only).
- Optional ESP adds configuration quest + MCM.

### Mod Compatibility
- **Open Cities Skyrim**: Exterior cells function as interiors; our preload request
  path handles them identically since we detect by `TESObjectCELL::IsInterior()`.
- **Alternate Start**: Hooks fire after SKSEMessaging `kDataLoaded` — safe.
- **Any mod that edits door records**: We read `TESObjectDOOR::linkedDoor` at
  runtime, so edited destinations are respected automatically.
- **ENB**: Loading screen suppression does not affect ENB's own render pipeline.
- **SkyrimSE v1.6.x (AE)**: Address IDs differ from 1.5.97. Code uses
  `REL::Module::IsAE()` guards and supplies both ID sets.

---

## 9. Build Requirements

- **Compiler**: MSVC 2022 (v143 toolset), C++23
- **CMake**: 3.26+
- **vcpkg**: for CommonLibSSE-NG, spdlog
- **CommonLibSSE-NG**: `CharmedBaryon/CommonLibSSE-NG` (supports SE + AE)
- **SKSE64**: Headers only at build time; runtime DLL from Nexus
- **Output**: `SkyCell.dll` → `Data/SKSE/Plugins/`
- **Papyrus**: Compiled via Creation Kit or `PapyrusCompiler.exe`
  → `Data/Scripts/`

---
