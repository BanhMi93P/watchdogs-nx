// gears-nx (2026-11-28): a port's look at the files the game opens. NtCreateFile (xboxkrnl_io.cpp) calls the hook on
// the opening thread with the guest's path (e.g. "D:\WarGame\Movies\EpicLogo.bik") before it opens the file, so a
// port can hold that thread there: Gears of War's disclaimer waits for A before the first movie is opened.
#pragma once

#include <string_view>

namespace rex::kernel::xboxkrnl {

using BeforeOpenHook = void (*)(std::string_view path);
// One hook; null for none (the default).
void SetBeforeOpenHook(BeforeOpenHook hook);

}  // namespace rex::kernel::xboxkrnl
