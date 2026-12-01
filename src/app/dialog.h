#pragma once
#include <windows.h>

#include <string>

// Message and yes/no boxes in the app's own style, instead of the grey system ones. They block
// until answered. `owner` may be null.
namespace app {

void ShowError(HWND owner, const std::wstring& title, const std::wstring& message);
// Enter answers yes, Escape answers no.
bool Ask(HWND owner, const std::wstring& title, const std::wstring& message);
// Offers an update: true to install it now. `autoUpdate` is the "Auto-update" tick, which the
// user can clear here too.
bool AskToUpdate(HWND owner, const std::wstring& message, bool& autoUpdate);

}  // namespace app
