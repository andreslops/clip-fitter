#pragma once
#include <string>

// Test builds only (build.bat selftest): drives the real windows on a monitor other than the
// main one, without taking focus, and writes timings and checks to a report.
//   ClipFitter.exe --selftest video.mp4 report.txt [--only-screen]
// With one screen it runs only when --only-screen says that screen may be covered.
namespace app {

// Returns the program's exit code.
int RunSelfTest(const std::wstring& video, const std::wstring& report, bool onlyScreenAllowed);

}  // namespace app
