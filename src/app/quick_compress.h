#pragma once
#include <string>

// "Compress with Clip Fitter" in the right-click menu: copies the whole video with the default
// settings, next to the original, without opening a window. The defaults are the ones the
// window starts with: the last size limit used, every audio track at 100 %, mixed into one.
namespace app {

// Returns the program's exit code. Shows a message only when it fails.
int QuickCompress(const std::wstring& source);

}  // namespace app
