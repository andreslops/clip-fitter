#include "core/process.h"

#include <thread>

#include "core/util.h"

namespace core {
namespace {

std::wstring Find(const wchar_t* exe) {
    std::vector<std::wstring> folders{ExeFolder()};      // the portable build carries its own ffmpeg
    std::wstring path(32767, L'\0');
    path.resize(GetEnvironmentVariableW(L"PATH", path.data(), (DWORD)path.size()));
    size_t start = 0;
    while (start <= path.size()) {
        size_t end = path.find(L';', start);
        if (end == std::wstring::npos) end = path.size();
        std::wstring folder = Trim(path.substr(start, end - start));
        if (folder.size() > 1 && folder.front() == L'"') folder = folder.substr(1, folder.size() - 2);
        if (!folder.empty()) folders.push_back(folder);
        start = end + 1;
    }
    folders.push_back(L"C:\\ffmpeg\\bin");
    for (const std::wstring& folder : folders) {
        std::wstring candidate = Join(folder, exe);
        if (FileExists(candidate)) return candidate;
    }
    return L"";
}

// Quotes one argument the way the C runtime of the started program takes it apart.
void Append(std::wstring& command, const std::wstring& argument) {
    if (!command.empty()) command += L' ';
    if (!argument.empty() && argument.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        command += argument;
        return;
    }
    command += L'"';
    size_t slashes = 0;
    for (wchar_t c : argument) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        command.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        command += c;
    }
    command.append(slashes * 2, L'\\');
    command += L'"';
}

struct Handle {
    HANDLE value = nullptr;
    ~Handle() { Close(); }
    void Close() {
        if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value);
        value = nullptr;
    }
};

void ReadAll(HANDLE pipe, const std::function<void(const char*, DWORD)>& chunk) {
    char buffer[4096];
    DWORD read = 0;
    while (ReadFile(pipe, buffer, sizeof buffer, &read, nullptr) && read) chunk(buffer, read);
}

}  // namespace

const std::wstring& Ffmpeg() {
    static const std::wstring path = Find(L"ffmpeg.exe");
    return path;
}

std::wstring Tail(const std::wstring& text, size_t count) {
    return text.size() > count ? text.substr(text.size() - count) : text;
}

void RunFfmpeg(const std::vector<std::wstring>& arguments, const CancelToken* cancel,
               const std::function<void(const std::string&)>& line) {
    if (Ffmpeg().empty()) throw Error(L"ffmpeg.exe was not found.");
    if (cancel && cancel->Cancelled()) throw Cancelled{};

    std::wstring command;
    Append(command, Ffmpeg());
    for (const std::wstring& argument : arguments) Append(command, argument);

    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    Handle outRead, outWrite, errRead, errWrite, input;
    if (!CreatePipe(&outRead.value, &outWrite.value, &inherit, 0) ||
        !CreatePipe(&errRead.value, &errWrite.value, &inherit, 0))
        throw Error(L"Could not create a pipe for ffmpeg.");
    SetHandleInformation(outRead.value, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(errRead.value, HANDLE_FLAG_INHERIT, 0);
    // An empty input, so that ffmpeg never waits for a key press.
    input.value = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);

    // Only these handles are inherited: another ffmpeg started at the same time must not hold
    // our pipe open.
    HANDLE inherited[] = {input.value, outWrite.value, errWrite.value};
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<char> attributes(size);
    auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
    InitializeProcThreadAttributeList(list, 1, 0, &size);
    UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited, sizeof inherited, nullptr, nullptr);

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof startup;
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = input.value;
    startup.StartupInfo.hStdOutput = outWrite.value;
    startup.StartupInfo.hStdError = errWrite.value;
    startup.lpAttributeList = list;
    PROCESS_INFORMATION process{};
    BOOL started = CreateProcessW(Ffmpeg().c_str(), command.data(), nullptr, nullptr, TRUE,
                                  CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                                  &startup.StartupInfo, &process);
    DeleteProcThreadAttributeList(list);
    if (!started) throw Error(L"ffmpeg could not be started.");
    CloseHandle(process.hThread);
    Handle running;
    running.value = process.hProcess;
    outWrite.Close();
    errWrite.Close();

    std::string errors;
    std::thread errorReader([&] {
        ReadAll(errRead.value, [&](const char* data, DWORD length) {
            errors.append(data, length);
            if (errors.size() > 20000) errors.erase(0, errors.size() - 10000);
        });
    });
    // Reading stdout blocks, so a second thread watches for cancellation and kills ffmpeg.
    Handle finished;
    finished.value = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::thread watcher;
    if (cancel) {
        watcher = std::thread([&] {
            HANDLE events[] = {cancel->Event(), finished.value};
            if (WaitForMultipleObjects(2, events, FALSE, INFINITE) == WAIT_OBJECT_0)
                TerminateProcess(running.value, 1);
        });
    }
    std::string pending;
    ReadAll(outRead.value, [&](const char* data, DWORD length) {
        if (!line) return;
        pending.append(data, length);
        size_t start = 0, end;
        while ((end = pending.find('\n', start)) != std::string::npos) {
            size_t stop = end > start && pending[end - 1] == '\r' ? end - 1 : end;
            line(pending.substr(start, stop - start));
            start = end + 1;
        }
        pending.erase(0, start);
    });
    WaitForSingleObject(running.value, INFINITE);
    SetEvent(finished.value);
    if (watcher.joinable()) watcher.join();
    errorReader.join();

    if (cancel && cancel->Cancelled()) throw Cancelled{};
    DWORD code = 1;
    GetExitCodeProcess(running.value, &code);
    if (code != 0) {
        std::wstring message = Trim(Wide(errors));
        throw Error(message.empty() ? L"ffmpeg failed" : Tail(message, 900));
    }
}

}  // namespace core
