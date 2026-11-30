#include "core/shell_menu.h"

#include <windows.h>

#include "core/util.h"

namespace core::shell_menu {
namespace {

const wchar_t* const kExtensions[] = {L".mp4", L".mkv", L".mov"};

// The entries. Explorer lists them in the order of their key names.
struct Entry {
    const wchar_t* name;
    const wchar_t* label;
    std::wstring arguments;
};
const Entry kEntries[] = {
    {L"ClipFitter", L"Open with Clip Fitter", L""},
    {L"ClipFitterCompress", L"Compress with Clip Fitter", std::wstring(kCompressArgument) + L" "},
};

std::wstring Command(const std::wstring& arguments) { return L"\"" + ExePath() + L"\" " + arguments + L"\"%1\""; }

bool SetValue(const std::wstring& key, const wchar_t* name, const std::wstring& value) {
    LSTATUS status = RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), name, REG_SZ, value.c_str(),
                                     (DWORD)((value.size() + 1) * sizeof(wchar_t)));
    if (status != ERROR_SUCCESS) SetLastError(status);
    return status == ERROR_SUCCESS;
}

}  // namespace

std::wstring& ClassesKey() {
    static std::wstring key = L"Software\\Classes";
    return key;
}

std::wstring KeyFor(const std::wstring& extension, const std::wstring& name) {
    return ClassesKey() + L"\\SystemFileAssociations\\" + extension + L"\\shell\\" + name;
}

bool IsAdded() {
    for (const wchar_t* extension : kExtensions) {
        for (const Entry& entry : kEntries) {
            wchar_t value[2048];
            DWORD size = sizeof value;
            std::wstring key = KeyFor(extension, entry.name) + L"\\command";
            if (RegGetValueW(HKEY_CURRENT_USER, key.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, value, &size) != ERROR_SUCCESS)
                return false;
            if (!EqualsIgnoreCase(value, Command(entry.arguments))) return false;
        }
    }
    return true;
}

bool Add() {
    for (const wchar_t* extension : kExtensions) {
        for (const Entry& entry : kEntries) {
            std::wstring key = KeyFor(extension, entry.name);
            if (!SetValue(key, nullptr, entry.label) || !SetValue(key, L"Icon", L"\"" + ExePath() + L"\",0") ||
                !SetValue(key + L"\\command", nullptr, Command(entry.arguments)))
                return false;
        }
    }
    return true;
}

}  // namespace core::shell_menu
