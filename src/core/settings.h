#pragma once
#include <string>

namespace core {

// What the app remembers between runs, kept as JSON in %APPDATA%\ClipFitter\settings.json.
// A missing or damaged file just means the defaults.
struct Settings {
    std::wstring sizeLimit = L"20";         // as typed in the OUTPUT column, in MB
    bool autoUpdate = true;                 // look for a new version when the app starts
    bool copyToClipboard = true;            // put each finished copy on the clipboard

    static std::wstring& FilePath();        // the self-test points this at a scratch file
    static Settings Load();
    void Save() const;                      // if that fails (read-only folder, say) they are not kept
};

// A size limit typed in MB, in bytes; 0 if it is not a usable number.
long long SizeLimitBytes(const std::wstring& text);

// "name (20MB).mp4" next to the original, numbered if that exists already.
std::wstring OutputPath(const std::wstring& source, const std::wstring& sizeLimit);

}  // namespace core
