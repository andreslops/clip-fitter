#include "core/settings.h"

#include <shlobj.h>

#include <cmath>
#include <regex>

#include "core/json.h"
#include "core/util.h"

namespace core {

std::wstring& Settings::FilePath() {
    static std::wstring path = [] {
        PWSTR folder = nullptr;
        std::wstring result;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &folder)))
            result = Join(Join(folder, L"ClipFitter"), L"settings.json");
        CoTaskMemFree(folder);
        return result;
    }();
    return path;
}

Settings Settings::Load() {
    Settings settings;
    HANDLE file = CreateFileW(FilePath().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return settings;
    char buffer[8192];
    DWORD read = 0;
    ReadFile(file, buffer, sizeof buffer, &read, nullptr);
    CloseHandle(file);

    const std::optional<Json> json = Json::Parse(Wide(std::string(buffer, read)));
    if (!json) return settings;
    if (const Json* limit = json->Find(L"SizeLimit"); limit && limit->kind == Json::Kind::String)
        settings.sizeLimit = limit->text;
    if (json->Text(L"AutoUpdate") == L"false") settings.autoUpdate = false;
    if (json->Text(L"CopyToClipboard") == L"false") settings.copyToClipboard = false;
    if (const Json* place = json->Find(L"Window"); place && place->kind == Json::Kind::Object) {
        auto number = [place](const wchar_t* name) { return (int)wcstol(place->Text(name).c_str(), nullptr, 10); };
        WindowPlace window{number(L"Left"), number(L"Top"), number(L"Width"), number(L"Height"),
                           place->Text(L"Maximized") == L"true"};
        if (window.width > 0 && window.height > 0) settings.window = window;
    }
    return settings;
}

void Settings::Save() const {
    CreateDirectoryW(Folder(FilePath()).c_str(), nullptr);
    HANDLE file = CreateFileW(FilePath().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    std::wstring window;
    if (this->window)
        window = Format(L",\r\n  \"Window\": { \"Left\": %d, \"Top\": %d, \"Width\": %d, \"Height\": %d, \"Maximized\": %ls }",
                        this->window->left, this->window->top, this->window->width, this->window->height,
                        this->window->maximized ? L"true" : L"false");
    const std::string text = Utf8(L"{\r\n  \"SizeLimit\": \"" + JsonEscape(sizeLimit) + L"\",\r\n  \"AutoUpdate\": " +
                                  (autoUpdate ? L"true" : L"false") + L",\r\n  \"CopyToClipboard\": " +
                                  (copyToClipboard ? L"true" : L"false") + window + L"\r\n}");
    DWORD written = 0;
    WriteFile(file, text.data(), (DWORD)text.size(), &written, nullptr);
    CloseHandle(file);
}

long long SizeLimitBytes(const std::wstring& typed) {
    std::wstring text = Trim(typed);
    for (wchar_t& c : text)
        if (c == L',') c = L'.';
    if (text.empty() || text.find_first_not_of(L"0123456789.eE+-") != std::wstring::npos) return 0;
    wchar_t* end = nullptr;
    double mb = wcstod(text.c_str(), &end);
    if (*end || !(mb > 0 && mb < 1e6)) return 0;
    return (long long)(mb * kMB);
}

std::wstring OutputPath(const std::wstring& source, const std::wstring& sizeLimit) {
    std::wstring stem = Join(Folder(source), FileStem(source));
    stem = std::regex_replace(stem, std::wregex(LR"( \([\d.]+MB\)( \d+)?$)"), L"");
    std::wstring tag;
    for (wchar_t c : Trim(sizeLimit))
        if ((c >= L'0' && c <= L'9') || c == L'.') tag += c;
    if (tag.empty()) tag = L"20";
    std::wstring path = stem + L" (" + tag + L"MB).mp4";
    for (int n = 2; FileExists(path); ++n) path = stem + L" (" + tag + L"MB) " + std::to_wstring(n) + L".mp4";
    return path;
}

}  // namespace core
