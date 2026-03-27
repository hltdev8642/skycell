// PapyrusFunctions.h — Native Papyrus function declarations for SkyCell.
// These functions are registered with the Papyrus VM and can be called
// from .psc scripts as:
//   SkyCell_Native.RequestPreload(akDoorRef)
#pragma once
#include "PCH.h"

namespace SkyCell::Papyrus {

/// Register all native functions with the Papyrus VM.
/// Called from the SKSE kPapyrusLoaded message handler.
bool RegisterFunctions(RE::BSScript::IVirtualMachine* vm);

}  // namespace SkyCell::Papyrus
