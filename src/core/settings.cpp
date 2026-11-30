#include "core/settings.h"

#include <shlobj.h>

#include <cmath>
#include <cwctype>
#include <regex>

#include "core/util.h"

namespace core {
namespace {

// Just enough JSON for a flat object of strings, numbers and true/false/null.
class Json {
public:
    explicit Json(const std::wstring& text) : text_(text) {}

    // Reads {"name": value, ...}; `member` gets each string value. False if the text is not valid.
    template <class Member>
    bool Object(Member member) {
        if (!Take(L'{')) return false;
        if (Take(L'}')) return AtEnd();
        do {
            std::wstring name, value;
            if (!String(name) || !Take(L':')) return false;
            Skip();
            if (at_ < text_.size() && text_[at_] == L'"') {
                if (!String(value)) return false;
                member(name, value);
            } else if (!Literal()) {
                return false;
            }
        } while (Take(L','));
        return Take(L'}') && AtEnd();
    }

private:
    void Skip() {
        while (at_ < text_.size() && (iswspace(text_[at_]) || text_[at_] == 0xFEFF)) ++at_;
    }
    bool Take(wchar_t c) {
        Skip();
        if (at_ >= text_.size() || text_[at_] != c) return false;
        ++at_;
        return true;
    }
    bool AtEnd() {
        Skip();
        return at_ == text_.size();
    }
    bool Literal() {
        size_t start = at_;
        while (at_ < text_.size() && (iswalnum(text_[at_]) || wcschr(L"+-.", text_[at_]))) ++at_;
        return at_ > start;
    }
    bool String(std::wstring& out) {
        if (!Take(L'"')) return false;
        while (at_ < text_.size()) {
            wchar_t c = text_[at_++];
            if (c == L'"') return true;
            if (c != L'\\') {
                out += c;
                continue;
            }
            if (at_ >= text_.size()) return false;
            wchar_t escape = text_[at_++];
            if (escape == L'u') {
                if (at_ + 4 > text_.size()) return false;
                out += (wchar_t)wcstoul(text_.substr(at_, 4).c_str(), nullptr, 16);
                at_ += 4;
            } else {
                out += escape == L'n' ? L'\n' : escape == L't' ? L'\t' : escape;
            }
        }
        return false;
    }

    const std::wstring& text_;
    size_t at_ = 0;
};

std::wstring Escape(const std::wstring& text) {
    std::wstring result;
    for (wchar_t c : text) {
        if (c == L'"' || c == L'\\') result += L'\\';
        if (c < 0x20) result += Format(L"\\u%04x", c);
        else result += c;
    }
    return result;
}

}  // namespace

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

    Settings loaded;
    std::wstring text = Wide(std::string(buffer, read));
    bool valid = Json(text).Object([&](const std::wstring& name, const std::wstring& value) {
        if (name == L"SizeLimit") loaded.sizeLimit = value;
    });
    return valid ? loaded : settings;
}

void Settings::Save() const {
    CreateDirectoryW(Folder(FilePath()).c_str(), nullptr);
    HANDLE file = CreateFileW(FilePath().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    std::string text = Utf8(L"{\r\n  \"SizeLimit\": \"" + Escape(sizeLimit) + L"\"\r\n}");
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
