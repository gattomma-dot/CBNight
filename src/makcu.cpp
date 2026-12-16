#include "makcu.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>

#include <windows.h>

namespace cb {
namespace {

constexpr DWORD kBufferBytes = 65536;

int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::wstring DevicePath(const std::string& port) {
    std::wstring path = L"\\\\.\\";
    for (char ch : port) path.push_back(static_cast<wchar_t>(static_cast<unsigned char>(ch)));
    return path;
}

// Opens and configures one COM port; INVALID_HANDLE_VALUE on any failure.
HANDLE OpenPort(const std::string& port, int baud) {
    HANDLE h = CreateFileW(DevicePath(port).c_str(), GENERIC_READ | GENERIC_WRITE,
                           0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return h;

    SetupComm(h, kBufferBytes, kBufferBytes);

    DCB dcb{};
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(h, &dcb)) { CloseHandle(h); return INVALID_HANDLE_VALUE; }
    dcb.BaudRate = static_cast<DWORD>(baud);
    dcb.ByteSize = 8;
    dcb.Parity = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fBinary = TRUE;
    dcb.fDtrControl = DTR_CONTROL_ENABLE;
    dcb.fRtsControl = RTS_CONTROL_DISABLE;
    dcb.fOutxCtsFlow = FALSE;
    dcb.fOutxDsrFlow = FALSE;
    dcb.fOutX = FALSE;
    dcb.fInX = FALSE;
    if (!SetCommState(h, &dcb)) { CloseHandle(h); return INVALID_HANDLE_VALUE; }

    // ReadIntervalTimeout = MAXDWORD makes ReadFile return as soon as a byte
    // is available or the constant timeout expires: a cheap poll, no blocking.
    COMMTIMEOUTS timeouts{};
    timeouts.ReadIntervalTimeout = MAXDWORD;
    timeouts.ReadTotalTimeoutConstant = 10;
    timeouts.ReadTotalTimeoutMultiplier = 0;
    timeouts.WriteTotalTimeoutConstant = 50;
    timeouts.WriteTotalTimeoutMultiplier = 0;
    if (!SetCommTimeouts(h, &timeouts)) { CloseHandle(h); return INVALID_HANDLE_VALUE; }

    PurgeComm(h, PURGE_RXCLEAR | PURGE_TXCLEAR);
    return h;
}

bool WriteAll(HANDLE h, const std::string& data) {
    size_t sent = 0;
    while (sent < data.size()) {
        DWORD written = 0;
        const DWORD chunk = static_cast<DWORD>(data.size() - sent);
        if (!WriteFile(h, data.data() + sent, chunk, &written, nullptr)) return false;
        if (written == 0) return false;
        sent += written;
    }
    return true;
}

// Sends km.version() and waits up to 400 ms for a "km." reply.
bool Handshake(HANDLE h, std::string* version) {
    const std::string cmd = makcu::CmdVersion();
    if (!WriteAll(h, cmd)) return false;

    std::string reply;
    char buf[256];
    const ULONGLONG deadline = GetTickCount64() + 400;
    while (GetTickCount64() < deadline) {
        DWORD got = 0;
        if (!ReadFile(h, buf, sizeof(buf), &got, nullptr)) return false;
        if (got > 0) reply.append(buf, got);
        if (reply.find("km.") != std::string::npos && reply.find('\n') != std::string::npos) break;
    }
    if (reply.find("km.") == std::string::npos) return false;

    const size_t end = reply.find_first_of("\r\n");
    if (version) *version = (end == std::string::npos) ? reply : reply.substr(0, end);
    return true;
}

int PortNumber(const std::string& port) {
    int n = 0;
    for (char ch : port) {
        if (std::isdigit(static_cast<unsigned char>(ch))) n = n * 10 + (ch - '0');
        else if (n != 0) break;
    }
    return n;
}

} // namespace

MakcuDevice::~MakcuDevice() {
    Disconnect();
}

bool MakcuDevice::TryOpenAt(const std::string& port, int baud, std::string* version) {
    HANDLE h = OpenPort(port, baud);
    if (h == INVALID_HANDLE_VALUE) return false;
    if (!Handshake(h, version)) { CloseHandle(h); return false; }
    handle_.store(h);
    baud_.store(baud);
    port_name_ = port;
    return true;
}

bool MakcuDevice::Connect(const std::string& port, int baud, std::string* error) {
    Disconnect();
    if (error) error->clear();

    std::vector<std::string> candidates;
    if (port.empty() || port == "AUTO") candidates = EnumeratePorts();
    else candidates.push_back(port);
    if (candidates.empty()) {
        if (error) *error = "no serial port found";
        return false;
    }

    const int requested = (baud > 0) ? baud : 4000000;
    std::vector<int> bauds{ requested };
    if (requested != 115200) bauds.push_back(115200);   // firmware/OS fallback

    std::string version;
    std::string tried;
    bool opened = false;
    for (const std::string& candidate : candidates) {
        for (int rate : bauds) {
            version.clear();
            if (TryOpenAt(candidate, rate, &version)) { opened = true; break; }
            if (!tried.empty()) tried += ", ";
            tried += candidate + "@" + std::to_string(rate);
        }
        if (opened) break;
    }
    if (!opened) {
        if (error) *error = "MAKCU handshake failed (" + tried + ")";
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(version_mu_);
        version_ = version;
    }

    // Silence command echo and start the button-mask stream.
    WriteRaw(makcu::CmdEcho(0));
    WriteRaw(makcu::CmdButtonsStream(1, 10));

    stop_ = false;
    connected_ = true;
    reader_ = std::thread(&MakcuDevice::ReaderLoop, this);

    if (error) *error = "connected on " + port_name_;
    return true;
}

void MakcuDevice::Disconnect() {
    // Stop new traffic first: Send()/QueryIsDown() check this flag before
    // touching the handle, so no write can enter while it is being closed.
    connected_.store(false);
    stop_ = true;

    HANDLE h = static_cast<HANDLE>(handle_.load());
    if (h) CancelIoEx(h, nullptr);
    if (reader_.joinable()) reader_.join();

    {
        // Closing under write_mu_ serialises with any write that passed the
        // connected_ check just before it was cleared.
        std::lock_guard<std::mutex> lock(write_mu_);
        h = static_cast<HANDLE>(handle_.load());
        if (h) {
            // Best effort: never leave the injected left button held down.
            const std::string release = makcu::CmdButton(1, 0);
            DWORD written = 0;
            WriteFile(h, release.data(), static_cast<DWORD>(release.size()), &written, nullptr);
            CloseHandle(h);
            handle_.store(nullptr);
        }
    }
    stop_ = false;
    baud_.store(0);

    {
        std::lock_guard<std::mutex> lock(buttons_mu_);
        parser_.Clear();
        buttons_ = 0;
        line_buf_.clear();
    }
    {
        std::lock_guard<std::mutex> lock(isdown_mu_);
        isdown_gate_.Reset();
        isdown_valid_ = false;
        isdown_value_ = false;
    }
    isdown_cv_.notify_all();
    {
        std::lock_guard<std::mutex> lock(version_mu_);
        version_.clear();
    }
    port_name_.clear();
}

void MakcuDevice::ReaderLoop() {
    uint8_t buf[1024];
    while (!stop_.load()) {
        HANDLE h = static_cast<HANDLE>(handle_.load());
        if (!h) break;

        DWORD got = 0;
        if (!ReadFile(h, buf, sizeof(buf), &got, nullptr)) break;
        if (got == 0) continue;

        {
            std::lock_guard<std::mutex> lock(buttons_mu_);
            parser_.Feed(buf, got);
            uint8_t mask = 0;
            while (parser_.Pop(mask)) buttons_ = mask;

            for (DWORD i = 0; i < got; ++i) {
                const char ch = static_cast<char>(buf[i]);
                if (ch == '\n') {
                    HandleLine(line_buf_);
                    line_buf_.clear();
                } else if (ch != '\r') {
                    if (line_buf_.size() < 256) line_buf_.push_back(ch);
                }
            }
        }
    }

    // Exiting without stop_ means the link died (unplug, I/O error): drop the
    // session so the UI stops claiming "Connected" and no bind stays latched.
    if (!stop_.load()) {
        connected_.store(false);
        {
            std::lock_guard<std::mutex> lock(buttons_mu_);
            parser_.Clear();
            buttons_ = 0;
            line_buf_.clear();
        }
        {
            std::lock_guard<std::mutex> lock(isdown_mu_);
            isdown_gate_.Reset();
            isdown_valid_ = false;
            isdown_value_ = false;
        }
        isdown_cv_.notify_all();
    }
}

void MakcuDevice::HandleLine(const std::string& line) {
    bool down = false;
    if (!makcu::ParseIsDownReply(line, &down)) return;
    {
        std::lock_guard<std::mutex> lock(isdown_mu_);
        if (isdown_gate_.Accept(down, &isdown_value_)) isdown_valid_ = true;
    }
    isdown_cv_.notify_all();
}

bool MakcuDevice::QueryIsDown(const char* key, int timeout_ms, bool* out) {
    if (!connected_.load() || !out) return false;

    std::unique_lock<std::mutex> lock(isdown_mu_);
    const int64_t now = NowMs();
    if (!isdown_gate_.Ready(now)) return false;   // still draining a late reply

    isdown_valid_ = false;
    isdown_gate_.OnSend(now);
    if (!WriteRaw(makcu::CmdIsDown(key))) {
        isdown_gate_.OnTimeout(now, timeout_ms);
        return false;
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    if (!isdown_cv_.wait_until(lock, deadline, [this] { return isdown_valid_; })) {
        isdown_gate_.OnTimeout(NowMs(), timeout_ms);
        return false;
    }

    *out = isdown_value_;
    return true;
}

bool MakcuDevice::WriteRaw(const std::string& data) {
    std::lock_guard<std::mutex> lock(write_mu_);
    HANDLE h = static_cast<HANDLE>(handle_.load());
    if (!h) return false;
    return WriteAll(h, data);
}

bool MakcuDevice::Send(const std::string& cmd) {
    if (!connected_.load()) return false;
    return WriteRaw(cmd);
}

std::string MakcuDevice::Version() const {
    std::lock_guard<std::mutex> lock(version_mu_);
    return version_;
}

uint8_t MakcuDevice::Buttons() const {
    std::lock_guard<std::mutex> lock(buttons_mu_);
    return buttons_;
}

std::vector<std::string> MakcuDevice::EnumeratePorts() {
    std::vector<std::string> out;

    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DEVICEMAP\\SERIALCOMM",
                      0, KEY_READ, &key) != ERROR_SUCCESS)
        return out;

    wchar_t name[256];
    wchar_t data[256];
    for (DWORD index = 0;; ++index) {
        DWORD name_len = static_cast<DWORD>(sizeof(name) / sizeof(name[0]));
        DWORD data_len = static_cast<DWORD>(sizeof(data));
        DWORD type = 0;
        const LONG rc = RegEnumValueW(key, index, name, &name_len, nullptr, &type,
                                      reinterpret_cast<LPBYTE>(data), &data_len);
        if (rc == ERROR_NO_MORE_ITEMS) break;
        if (rc != ERROR_SUCCESS || type != REG_SZ || data_len == 0) continue;

        std::string port;
        for (const wchar_t* p = data; *p != L'\0'; ++p)
            port.push_back(static_cast<char>(static_cast<unsigned char>(*p)));
        if (!port.empty()) out.push_back(port);
    }
    RegCloseKey(key);

    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) {
        const int na = PortNumber(a), nb = PortNumber(b);
        if (na != nb) return na < nb;
        return a < b;
    });
    return out;
}

} // namespace cb
