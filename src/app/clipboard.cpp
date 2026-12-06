#include "app/clipboard.h"

#include <shlobj.h>

#include <cstring>

namespace app {
namespace {

// A global memory block holding `size` bytes, to hand to the clipboard.
HGLOBAL Block(const void* bytes, size_t size) {
    HGLOBAL block = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, size);
    if (!block) return nullptr;
    void* at = GlobalLock(block);
    if (!at) {
        GlobalFree(block);
        return nullptr;
    }
    std::memcpy(at, bytes, size);
    GlobalUnlock(block);
    return block;
}

}  // namespace

bool CopyFileToClipboard(HWND owner, const std::wstring& path) {
    // A DROPFILES header, then the names, each ended by a zero and the list by one more.
    const size_t names = (path.size() + 2) * sizeof(wchar_t);
    std::string list(sizeof(DROPFILES) + names, '\0');
    DROPFILES& header = *reinterpret_cast<DROPFILES*>(list.data());
    header.pFiles = sizeof(DROPFILES);
    header.fWide = TRUE;
    std::memcpy(list.data() + sizeof(DROPFILES), path.c_str(), path.size() * sizeof(wchar_t));

    HGLOBAL files = Block(list.data(), list.size());
    const DWORD copy = DROPEFFECT_COPY;
    HGLOBAL effect = Block(&copy, sizeof copy);
    if (!files || !effect || !OpenClipboard(owner)) {
        if (files) GlobalFree(files);
        if (effect) GlobalFree(effect);
        return false;
    }
    EmptyClipboard();
    // The clipboard owns a block once it accepts it.
    bool copied = SetClipboardData(CF_HDROP, files) != nullptr;
    if (!copied) GlobalFree(files);
    // Says that pasting copies the file rather than moves it.
    if (!SetClipboardData(RegisterClipboardFormatW(L"Preferred DropEffect"), effect)) GlobalFree(effect);
    CloseClipboard();
    return copied;
}

}  // namespace app
