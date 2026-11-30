#pragma once
#include <string>

// The "Open with Clip Fitter" and "Compress with Clip Fitter" entries in Explorer's right-click
// menu for video files, added for the current user only (no administrator rights).
// context-menu.ps1 writes the same keys.
namespace core::shell_menu {

// Where the file type keys live. The self-test points this somewhere harmless.
std::wstring& ClassesKey();

std::wstring KeyFor(const std::wstring& extension, const std::wstring& name = L"ClipFitter");

// Whether every video type has every entry, running this exe (not an older copy).
bool IsAdded();

// False if the registry could not be written (the reason is in GetLastError).
bool Add();

// Command line of "Compress with Clip Fitter": ClipFitter.exe --compress video
constexpr const wchar_t* kCompressArgument = L"--compress";

}  // namespace core::shell_menu
