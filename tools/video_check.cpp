// Video pipeline self-test: drives VideoReceiver with the fake MJPEG sender and
// checks decoding, scaling and repeated Start/Stop shutdown. No GUI and no
// administrator rights needed. Build/run it through run_video_check.bat.
//
// Exit code 0 = all checks passed.

#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

#include <windows.h>

#include "video.hpp"

namespace {

constexpr int kPort = 12399;
constexpr int kSourceWidth = 1280;
constexpr int kSourceHeight = 720;

std::string ExeDir() {
    char path[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, path, MAX_PATH);
    std::string dir(path);
    const size_t slash = dir.find_last_of("\\/");
    dir.resize(slash == std::string::npos ? 0 : slash + 1);
    return dir;
}

bool LaunchSender(PROCESS_INFORMATION* pi) {
    const std::string sender = ExeDir() + "fake_sender.exe";
    if (GetFileAttributesA(sender.c_str()) == INVALID_FILE_ATTRIBUTES) {
        std::printf("fake_sender.exe not found next to the check: %s\n", sender.c_str());
        return false;
    }

    std::string command = "\"" + sender + "\" 127.0.0.1 " + std::to_string(kPort) + " " +
                          std::to_string(kSourceWidth) + " " + std::to_string(kSourceHeight);
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    if (!CreateProcessA(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                        &si, pi)) {
        std::printf("cannot start the sender (error %lu)\n", GetLastError());
        return false;
    }
    return true;
}

void StopSender(PROCESS_INFORMATION& pi) {
    TerminateProcess(pi.hProcess, 0);
    WaitForSingleObject(pi.hProcess, 2000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

} // namespace

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("video self-test: UDP 127.0.0.1:%d, %dx%d source\n", kPort, kSourceWidth,
                kSourceHeight);

    VideoReceiver receiver;
    receiver.SetDecodeScale(2);   // 1/2: 1280x720 must arrive as 640x360
    std::string error;
    if (!receiver.Start("127.0.0.1", kPort, &error)) {
        std::printf("FAILED: receiver start: %s\n", error.c_str());
        return 1;
    }

    PROCESS_INFORMATION sender{};
    if (!LaunchSender(&sender)) {
        receiver.Stop();
        return 1;
    }

    for (int i = 1; i <= 6; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        const VideoStats s = receiver.Stats();
        std::printf("  t=%dms frames=%llu skipped=%llu incomplete=%llu bad=%llu %dx%d\n", i * 500,
                    static_cast<unsigned long long>(s.frames),
                    static_cast<unsigned long long>(s.skipped),
                    static_cast<unsigned long long>(s.incomplete),
                    static_cast<unsigned long long>(s.bad_decode), s.width, s.height);
    }

    FramePtr latest = receiver.Latest();
    VideoStats stats = receiver.Stats();

    const bool stream_ok = stats.frames >= 30 && stats.bad_decode == 0 &&
                           stats.width == kSourceWidth / 2 && stats.height == kSourceHeight / 2 &&
                           latest && latest->seq > 0 &&
                           latest->bgra.size() ==
                               static_cast<size_t>(kSourceWidth / 2) * (kSourceHeight / 2) * 4;

    // The UI restarts the receiver from Apply/Disconnect; make sure repeated
    // shutdowns under live traffic stay clean (this used to fault inside the
    // WIC factory release after CoUninitialize).
    bool cycles_ok = true;
    for (int i = 0; i < 10 && cycles_ok; ++i) {
        receiver.Stop();
        std::string cycle_error;
        if (!receiver.Start("127.0.0.1", kPort, &cycle_error)) {
            std::printf("  cycle %d: start failed: %s\n", i, cycle_error.c_str());
            cycles_ok = false;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
    }
    receiver.Stop();
    std::printf("  shutdown cycles: %s\n", cycles_ok ? "ok (10)" : "FAILED");

    StopSender(sender);

    const bool ok = stream_ok && cycles_ok;
    std::printf("frames=%llu fps=%d skipped=%llu incomplete=%llu bad_decode=%llu %dx%d seq=%llu\n",
                static_cast<unsigned long long>(stats.frames), stats.fps,
                static_cast<unsigned long long>(stats.skipped),
                static_cast<unsigned long long>(stats.incomplete),
                static_cast<unsigned long long>(stats.bad_decode), stats.width, stats.height,
                latest ? static_cast<unsigned long long>(latest->seq) : 0ull);
    std::printf(ok ? "VIDEO PIPELINE OK\n" : "VIDEO PIPELINE FAILED\n");
    return ok ? 0 : 1;
}
