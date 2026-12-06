#pragma once
#include <functional>
#include <optional>
#include <string>

#include "core/process.h"       // CancelToken

// Updating from the project's releases on GitHub. A release is tagged "v3.1.0" and carries
// ClipFitter.zip as build-portable.ps1 makes it.
namespace core::update {

// The argument the app runs itself with, as administrator, to install a downloaded zip.
constexpr wchar_t kInstallArgument[] = L"--install-update";

struct Release {
    std::wstring version;               // "3.1.0"
    std::wstring address;               // of the zip
    std::wstring sha256;                // of the zip, in hex
    long long size = 0;                 // of the zip
    std::wstring notes;                 // what the release says is new, as plain text; may be empty
};

// Where the latest release is described. The self-test empties it.
std::wstring& LatestAddress();

// The latest release, if it is newer than this build. Nothing if it is not, or if GitHub cannot
// be asked. Blocks.
std::optional<Release> FindNewer();

// Downloads the release's zip to `path` and checks it. `progress` goes from 0 to 1.
// Throws Error or Cancelled, leaving no file.
void Download(const Release& release, const std::wstring& path, const CancelToken& cancel,
              const std::function<void(double)>& progress);

// Whether this process may write to the folder. If not, installing needs an administrator.
bool CanWrite(const std::wstring& folder);

// Replaces the app's files in `folder` with those in the zip. The zip must be the latest
// release's, which is asked for again here: an administrator is given a file anyone could have
// written. Throws Error, leaving the folder as it was.
void Install(const std::wstring& zip, const std::wstring& folder);

// Deletes what Install left of earlier versions, as far as it can.
void RemovePrevious(const std::wstring& folder);

}  // namespace core::update
