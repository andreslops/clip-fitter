#pragma once
#include <windows.h>

#include <string>

namespace app {

// Puts the file on the clipboard the way Explorer's Copy does, so that pasting in a chat or in a
// folder gives the file itself. Returns false if the clipboard could not be filled.
bool CopyFileToClipboard(HWND owner, const std::wstring& path);

}  // namespace app
