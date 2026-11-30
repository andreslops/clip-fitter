#pragma once
#include <windows.h>

#include <optional>
#include <string>

// Windows' own boxes for choosing files.
namespace app {

std::optional<std::wstring> ChooseVideo(HWND owner);
std::optional<std::wstring> ChooseOutput(HWND owner, const std::wstring& current);

}  // namespace app
