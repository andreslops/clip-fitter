#pragma once
#include <windows.h>

#include <atomic>
#include <functional>
#include <string>
#include <vector>

// Finding and running ffmpeg.exe, which does the encoding.
namespace core {

// A cancel request shared between the window and a worker thread.
class CancelToken {
public:
    CancelToken() : event_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    ~CancelToken() { CloseHandle(event_); }
    CancelToken(const CancelToken&) = delete;
    CancelToken& operator=(const CancelToken&) = delete;

    void Cancel() { SetEvent(event_); }
    bool Cancelled() const { return WaitForSingleObject(event_, 0) == WAIT_OBJECT_0; }
    HANDLE Event() const { return event_; }

private:
    HANDLE event_;
};

struct Cancelled {};

// The path of ffmpeg.exe: next to the app, on PATH, or in C:\ffmpeg\bin. Empty if nowhere.
const std::wstring& Ffmpeg();

// Runs ffmpeg with these arguments. `line` receives each line written to stdout. Throws Error
// with the end of what ffmpeg wrote to stderr if it fails, Cancelled if cancelled.
void RunFfmpeg(const std::vector<std::wstring>& arguments, const CancelToken* cancel = nullptr,
               const std::function<void(const std::string&)>& line = {});

// The last `count` characters of a long message.
std::wstring Tail(const std::wstring& text, size_t count);

}  // namespace core
