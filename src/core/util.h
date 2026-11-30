#pragma once
#include <windows.h>

#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

// Small helpers used everywhere: strings, formatting, files and posting work to the UI thread.
namespace core {

// Sizes use 1 MB = 1,000,000 bytes, the unit upload limits are usually given in.
constexpr long long kMB = 1'000'000;

// Something failed in a way the user should be told about.
struct Error : std::runtime_error {
    explicit Error(const std::wstring& message);
    std::wstring message;
};

std::string Utf8(const std::wstring& text);
std::wstring Wide(const std::string& text);

// printf into a wstring. The C locale is never changed, so numbers always use '.'.
std::wstring Format(const wchar_t* format, ...);

// Up to `decimals` digits after the point, without trailing zeros ("0.##").
std::wstring Trimmed(double value, int decimals);

std::wstring Trim(const std::wstring& text);
bool EqualsIgnoreCase(const std::wstring& a, const std::wstring& b);
bool EndsWithIgnoreCase(const std::wstring& text, const std::wstring& end);

// ---- paths and files
std::wstring ExePath();
std::wstring ExeFolder();
std::wstring FullPath(const std::wstring& path);             // empty if the name cannot be used
std::wstring FileName(const std::wstring& path);             // "name.mp4"
std::wstring FileStem(const std::wstring& path);             // "name"
std::wstring Folder(const std::wstring& path);               // without the trailing backslash
std::wstring Join(const std::wstring& folder, const std::wstring& name);
std::wstring TempFolder();                                   // ends with a backslash
bool FileExists(const std::wstring& path);
long long FileSize(const std::wstring& path);                // -1 if it cannot be read
std::wstring RandomHex(int length);

// ---- the UI thread
// Call once on the UI thread before anything posts to it.
void InitUiThread();
// Runs fn on the UI thread, soon. Safe from any thread; dropped after ShutdownUiThread.
void PostToUi(std::function<void()> fn);
void ShutdownUiThread();

}  // namespace core
