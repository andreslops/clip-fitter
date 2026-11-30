#include "app/file_dialogs.h"

#include <shobjidl.h>
#include <wrl/client.h>

#include "core/util.h"

namespace app {
namespace {

using Microsoft::WRL::ComPtr;

std::optional<std::wstring> Show(IFileDialog* dialog, HWND owner) {
    if (FAILED(dialog->Show(owner))) return std::nullopt;
    ComPtr<IShellItem> item;
    PWSTR path = nullptr;
    if (FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) return std::nullopt;
    std::wstring chosen = path;
    CoTaskMemFree(path);
    return chosen;
}

}  // namespace

std::optional<std::wstring> ChooseVideo(HWND owner) {
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        return std::nullopt;
    const COMDLG_FILTERSPEC filters[] = {{L"Videos", L"*.mp4;*.mkv;*.mov;*.webm;*.avi;*.m4v;*.ts"}, {L"All files", L"*.*"}};
    dialog->SetFileTypes(2, filters);
    dialog->SetTitle(L"Open video");
    return Show(dialog.Get(), owner);
}

std::optional<std::wstring> ChooseOutput(HWND owner, const std::wstring& current) {
    ComPtr<IFileSaveDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        return std::nullopt;
    const COMDLG_FILTERSPEC filters[] = {{L"MP4 video", L"*.mp4"}};
    dialog->SetFileTypes(1, filters);
    dialog->SetDefaultExtension(L"mp4");
    dialog->SetTitle(L"Save copy as");
    const std::wstring folder = core::Folder(current);
    ComPtr<IShellItem> start;
    if (!folder.empty() && SUCCEEDED(SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_PPV_ARGS(&start))))
        dialog->SetFolder(start.Get());
    const std::wstring name = core::FileName(current);
    if (!name.empty()) dialog->SetFileName(name.c_str());
    return Show(dialog.Get(), owner);
}

}  // namespace app
