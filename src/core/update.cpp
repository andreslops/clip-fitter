#include "core/update.h"

#include <windows.h>

#include <bcrypt.h>
#include <winhttp.h>

#include <algorithm>
#include <filesystem>
#include <vector>

#include "core/json.h"
#include "core/util.h"
#include "res/version.h"

namespace core::update {
namespace {

namespace fs = std::filesystem;

constexpr wchar_t kZipName[] = L"ClipFitter.zip";       // the release's file, with one
constexpr wchar_t kZipFolder[] = L"ClipFitter";         // folder in it
constexpr wchar_t kStageName[] = L"ClipFitter-update";  // where it is unpacked, in the app's folder
constexpr wchar_t kOldEnd[] = L".clipfitter-old";       // ends the name of a replaced file
constexpr size_t kLargestAnswer = 1'000'000;            // of GitHub's description of a release

// ---- HTTP

struct Internet {
    HINTERNET value;
    ~Internet() {
        if (value) WinHttpCloseHandle(value);
    }
};

// Reads `address`, handing the body to `chunk` as it arrives.
void Get(const std::wstring& address, const CancelToken* cancel, const std::function<void(const char*, DWORD)>& chunk) {
    const Error unreachable(L"GitHub could not be reached.");
    URL_COMPONENTS parts{sizeof parts};
    parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = (DWORD)-1;
    if (!WinHttpCrackUrl(address.c_str(), 0, 0, &parts)) throw unreachable;
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    const std::wstring path = std::wstring(parts.lpszUrlPath, parts.dwUrlPathLength) +
                              std::wstring(parts.lpszExtraInfo, parts.dwExtraInfoLength);

    Internet session{WinHttpOpen(L"ClipFitter", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0)};
    if (!session.value) throw unreachable;
    WinHttpSetTimeouts(session.value, 10000, 10000, 10000, 30000);
    Internet connection{WinHttpConnect(session.value, host.c_str(), parts.nPort, 0)};
    if (!connection.value) throw unreachable;
    Internet request{WinHttpOpenRequest(connection.value, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                        WINHTTP_DEFAULT_ACCEPT_TYPES,
                                        parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)};
    if (!request.value || !WinHttpSendRequest(request.value, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.value, nullptr))
        throw unreachable;
    DWORD status = 0, size = sizeof status;
    WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size,
                        nullptr);
    if (status != 200) throw Error(Format(L"GitHub answered with error %lu.", status));

    std::vector<char> buffer(64 * 1024);
    for (;;) {
        if (cancel && cancel->Cancelled()) throw Cancelled{};
        DWORD read = 0;
        if (!WinHttpReadData(request.value, buffer.data(), (DWORD)buffer.size(), &read))
            throw Error(L"The connection to GitHub was lost.");
        if (!read) return;
        chunk(buffer.data(), read);
    }
}

// ---- releases

// "3.1.0" as numbers; empty if it is not such a version.
std::vector<long> Numbers(const std::wstring& version) {
    if (version.empty() || version.find_first_not_of(L"0123456789.") != std::wstring::npos) return {};
    std::vector<long> numbers;
    for (size_t start = 0; start <= version.size();) {
        numbers.push_back(wcstol(version.c_str() + start, nullptr, 10));
        const size_t dot = version.find(L'.', start);
        start = dot == std::wstring::npos ? version.size() + 1 : dot + 1;
    }
    numbers.resize(4);
    return numbers;
}

// The release's description as plain lines: GitHub's Markdown marks are left out, and a very long
// text is cut.
std::wstring PlainNotes(std::wstring text) {
    constexpr size_t kLongest = 3000;
    std::wstring plain;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'\r') continue;
        if (text[i] == L'*' || text[i] == L'`') continue;
        // Heading marks at the start of a line.
        if (text[i] == L'#' && (plain.empty() || plain.back() == L'\n')) {
            while (i + 1 < text.size() && (text[i + 1] == L'#' || text[i + 1] == L' ')) ++i;
            continue;
        }
        plain += text[i];
    }
    plain = Trim(plain);
    if (plain.size() > kLongest) plain = Trim(plain.substr(0, kLongest)) + L"...";
    return plain;
}

// GitHub's description of a release, if it is of a newer version and complete.
std::optional<Release> Read(const std::wstring& text) {
    const std::optional<Json> json = Json::Parse(text);
    if (!json) return std::nullopt;
    Release release;
    release.version = json->Text(L"tag_name");
    release.notes = PlainNotes(json->Text(L"body"));
    if (!release.version.empty() && (release.version[0] == L'v' || release.version[0] == L'V'))
        release.version.erase(0, 1);
    const std::vector<long> offered = Numbers(release.version);
    if (offered.empty() || offered <= Numbers(L"" VERSION_TEXT)) return std::nullopt;

    const Json* assets = json->Find(L"assets");
    if (!assets) return std::nullopt;
    for (const Json& asset : assets->items) {
        if (asset.Text(L"name") != kZipName) continue;
        release.address = asset.Text(L"browser_download_url");
        release.size = _wtoi64(asset.Text(L"size").c_str());
        const std::wstring digest = asset.Text(L"digest");          // "sha256:0123..."
        if (digest.starts_with(L"sha256:")) release.sha256 = digest.substr(7);
    }
    if (release.address.empty() || release.size <= 0 || release.sha256.size() != 64) return std::nullopt;
    return release;
}

// ---- the zip

std::wstring Sha256(const std::wstring& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return L"";
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    unsigned char digest[32]{};
    bool good = BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
                BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0;
    std::vector<unsigned char> buffer(256 * 1024);
    DWORD read = 0;
    while (good && (good = ReadFile(file, buffer.data(), (DWORD)buffer.size(), &read, nullptr) != FALSE) && read)
        good = BCryptHashData(hash, buffer.data(), read, 0) >= 0;
    good = good && BCryptFinishHash(hash, digest, sizeof digest, 0) >= 0;
    if (hash) BCryptDestroyHash(hash);
    if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
    CloseHandle(file);
    std::wstring hex;
    for (unsigned char byte : digest) hex += Format(L"%02x", byte);
    return good ? hex : L"";
}

void Verify(const std::wstring& zip, const Release& release) {
    if (FileSize(zip) != release.size || !EqualsIgnoreCase(Sha256(zip), release.sha256))
        throw Error(L"The downloaded update is damaged.");
}

// Unpacks the zip in `folder` there, with the tar that comes with Windows.
void Unpack(const std::wstring& folder) {
    wchar_t system[MAX_PATH]{};
    GetSystemDirectoryW(system, MAX_PATH);
    const std::wstring tar = Join(system, L"tar.exe");
    // Run in the folder, so that no path (tar mangles unusual ones) is on its command line.
    std::wstring command = L"tar.exe -xf " + std::wstring(kZipName);
    STARTUPINFOW startup{sizeof startup};
    PROCESS_INFORMATION process{};
    DWORD code = 1;
    if (CreateProcessW(tar.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, folder.c_str(),
                       &startup, &process)) {
        WaitForSingleObject(process.hProcess, INFINITE);
        GetExitCodeProcess(process.hProcess, &code);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
    if (code != 0) throw Error(L"The update could not be unpacked.");
}

// ---- replacing the files

// Moves the files of `source` into `folder`, all of them or none.
void Replace(const std::wstring& source, const std::wstring& folder) {
    // The zip carries ffmpeg.exe. A copy of the app that uses another one keeps doing so.
    const bool ownFfmpeg = FileExists(Join(folder, L"ffmpeg.exe"));
    struct File {
        std::wstring target, old;           // `old` is empty if there was no such file
    };
    std::vector<File> replaced;
    const std::wstring suffix = L"." + RandomHex(6) + kOldEnd;
    bool good = true;
    std::error_code error;
    for (const fs::directory_entry& entry : fs::directory_iterator(source, error)) {
        if (!entry.is_regular_file()) continue;
        const std::wstring name = entry.path().filename().wstring();
        if (!ownFfmpeg && (EqualsIgnoreCase(name, L"ffmpeg.exe") || EqualsIgnoreCase(name, L"ffmpeg-LICENSE.txt")))
            continue;
        File file{Join(folder, name), L""};
        // A file in use (this program, its libraries) cannot be overwritten, but can be renamed.
        if (FileExists(file.target)) {
            file.old = file.target + suffix;
            good = MoveFileExW(file.target.c_str(), file.old.c_str(), 0) != FALSE;
            if (!good) break;
        }
        good = MoveFileExW(entry.path().c_str(), file.target.c_str(), 0) != FALSE;
        replaced.push_back(file);
        if (!good) break;
    }
    if (!good || error) {
        for (auto file = replaced.rbegin(); file != replaced.rend(); ++file) {
            DeleteFileW(file->target.c_str());
            if (!file->old.empty()) MoveFileExW(file->old.c_str(), file->target.c_str(), 0);
        }
        throw Error(L"The app's files could not be replaced.");
    }
    // Those still in use go when Windows next starts (only an administrator can ask for that;
    // otherwise RemovePrevious gets them).
    for (const File& file : replaced)
        if (!file.old.empty() && !DeleteFileW(file.old.c_str()))
            MoveFileExW(file.old.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
}

}  // namespace

std::wstring& LatestAddress() {
    static std::wstring address = L"https://api.github.com/repos/andreslops/clip-fitter/releases/latest";
    return address;
}

std::optional<Release> FindNewer() {
    try {
        std::string answer;
        Get(LatestAddress(), nullptr, [&](const char* data, DWORD length) {
            if (answer.size() + length > kLargestAnswer) throw Error(L"GitHub's answer is too long.");
            answer.append(data, length);
        });
        return Read(Wide(answer));
    } catch (const Error&) {
        return std::nullopt;            // offline, or no release yet
    }
}

void Download(const Release& release, const std::wstring& path, const CancelToken& cancel,
              const std::function<void(double)>& progress) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) throw Error(L"The update could not be saved to " + path);
    try {
        long long received = 0;
        Get(release.address, &cancel, [&](const char* data, DWORD length) {
            DWORD written = 0;
            received += length;
            if (received > release.size) throw Error(L"The downloaded update is damaged.");
            if (!WriteFile(file, data, length, &written, nullptr) || written != length)
                throw Error(L"The update could not be saved: is the disk full?");
            progress((double)received / release.size);
        });
        CloseHandle(file);
        file = INVALID_HANDLE_VALUE;
        Verify(path, release);
    } catch (...) {
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
        DeleteFileW(path.c_str());
        throw;
    }
}

bool CanWrite(const std::wstring& folder) {
    HANDLE file = CreateFileW(Join(folder, L"ClipFitter-write-test.tmp").c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    CloseHandle(file);
    return true;
}

void Install(const std::wstring& zip, const std::wstring& folder) {
    const std::optional<Release> release = FindNewer();
    if (!release) throw Error(L"The latest release could not be read from GitHub.");

    // Everything is checked and unpacked in the app's folder, where only those who may change
    // the app can touch it.
    const std::wstring stage = Join(folder, kStageName);
    struct Stage {
        std::wstring path;
        void Remove() const {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
        ~Stage() { Remove(); }
    };
    const Stage cleanup{stage};
    cleanup.Remove();               // of an attempt that was interrupted
    if (!CreateDirectoryW(stage.c_str(), nullptr)) throw Error(L"Could not write to " + folder);

    const std::wstring copy = Join(stage, kZipName);
    if (!CopyFileW(zip.c_str(), copy.c_str(), FALSE)) throw Error(L"The downloaded update could not be copied.");
    Verify(copy, *release);
    Unpack(stage);
    const std::wstring source = Join(stage, kZipFolder);
    if (!FileExists(Join(source, L"ClipFitter.exe"))) throw Error(L"The update does not contain ClipFitter.exe.");
    Replace(source, folder);
}

void RemovePrevious(const std::wstring& folder) {
    std::error_code error;
    for (const fs::directory_entry& entry : fs::directory_iterator(folder, error))
        if (EndsWithIgnoreCase(entry.path().wstring(), kOldEnd)) DeleteFileW(entry.path().c_str());
}

}  // namespace core::update
