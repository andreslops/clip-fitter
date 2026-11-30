#include "core/util.h"

#include <cstdarg>
#include <cwctype>
#include <random>

namespace core {
namespace {

HWND g_uiWindow = nullptr;      // message-only window that receives posted work
constexpr UINT kRun = WM_APP + 1;

LRESULT CALLBACK UiProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == kRun) {
        auto* fn = reinterpret_cast<std::function<void()>*>(lParam);
        (*fn)();
        delete fn;
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

}  // namespace

Error::Error(const std::wstring& text) : std::runtime_error(Utf8(text)), message(text) {}

std::string Utf8(const std::wstring& text) {
    int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string result(length, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), result.data(), length, nullptr, nullptr);
    return result;
}

std::wstring Wide(const std::string& text) {
    int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0);
    std::wstring result(length, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), result.data(), length);
    return result;
}

std::wstring Format(const wchar_t* format, ...) {
    va_list args, copy;
    va_start(args, format);
    va_copy(copy, args);
    int length = _vscwprintf(format, copy);
    va_end(copy);
    std::wstring result(length > 0 ? length : 0, L'\0');
    if (length > 0) vswprintf_s(result.data(), length + 1, format, args);
    va_end(args);
    return result;
}

std::wstring Trimmed(double value, int decimals) {
    std::wstring text = Format(L"%.*f", decimals, value);
    if (text.find(L'.') != std::wstring::npos) {
        while (text.back() == L'0') text.pop_back();
        if (text.back() == L'.') text.pop_back();
    }
    return text;
}

std::wstring Trim(const std::wstring& text) {
    size_t first = 0, last = text.size();
    while (first < last && iswspace(text[first])) ++first;
    while (last > first && iswspace(text[last - 1])) --last;
    return text.substr(first, last - first);
}

bool EqualsIgnoreCase(const std::wstring& a, const std::wstring& b) {
    return CompareStringOrdinal(a.c_str(), (int)a.size(), b.c_str(), (int)b.size(), TRUE) == CSTR_EQUAL;
}

bool EndsWithIgnoreCase(const std::wstring& text, const std::wstring& end) {
    return text.size() >= end.size() && EqualsIgnoreCase(text.substr(text.size() - end.size()), end);
}

std::wstring ExePath() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        DWORD length = GetModuleFileNameW(nullptr, path.data(), (DWORD)path.size());
        if (length < path.size()) {
            path.resize(length);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

std::wstring ExeFolder() { return Folder(ExePath()); }

std::wstring FullPath(const std::wstring& path) {
    if (path.empty() || path.find_first_of(L"<>\"|?*", 0) != std::wstring::npos) return L"";
    DWORD length = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (!length) return L"";
    std::wstring result(length, L'\0');
    result.resize(GetFullPathNameW(path.c_str(), length, result.data(), nullptr));
    return result;
}

std::wstring FileName(const std::wstring& path) {
    size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

std::wstring FileStem(const std::wstring& path) {
    std::wstring name = FileName(path);
    size_t dot = name.find_last_of(L'.');
    return dot == std::wstring::npos || dot == 0 ? name : name.substr(0, dot);
}

std::wstring Folder(const std::wstring& path) {
    size_t slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return L"";
    if (slash == 2 && path[1] == L':') return path.substr(0, 3);    // "C:\"
    return path.substr(0, slash);
}

std::wstring Join(const std::wstring& folder, const std::wstring& name) {
    if (folder.empty()) return name;
    return folder.back() == L'\\' || folder.back() == L'/' ? folder + name : folder + L"\\" + name;
}

std::wstring TempFolder() {
    wchar_t path[MAX_PATH + 2];
    DWORD length = GetTempPathW(MAX_PATH + 1, path);
    return std::wstring(path, length);
}

bool FileExists(const std::wstring& path) {
    DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

long long FileSize(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return -1;
    return (long long)((unsigned long long)data.nFileSizeHigh << 32 | data.nFileSizeLow);
}

std::wstring RandomHex(int length) {
    static std::mt19937_64 random{std::random_device{}() ^ GetTickCount64()};
    std::wstring result;
    while ((int)result.size() < length) result += Format(L"%016llx", (unsigned long long)random());
    result.resize(length);
    return result;
}

void InitUiThread() {
    WNDCLASSW windowClass{};
    windowClass.lpfnWndProc = UiProc;
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.lpszClassName = L"ClipFitterDispatcher";
    RegisterClassW(&windowClass);
    g_uiWindow = CreateWindowExW(0, windowClass.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                                 windowClass.hInstance, nullptr);
}

void PostToUi(std::function<void()> fn) {
    auto* copy = new std::function<void()>(std::move(fn));
    if (!g_uiWindow || !PostMessageW(g_uiWindow, kRun, 0, reinterpret_cast<LPARAM>(copy))) delete copy;
}

void ShutdownUiThread() {
    HWND window = g_uiWindow;
    g_uiWindow = nullptr;
    if (!window) return;
    MSG message;
    while (PeekMessageW(&message, window, kRun, kRun, PM_REMOVE))
        delete reinterpret_cast<std::function<void()>*>(message.lParam);
    DestroyWindow(window);
}

}  // namespace core
