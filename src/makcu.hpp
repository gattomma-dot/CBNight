#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "makcu_proto.hpp"

namespace cb {

// Serial link to a MAKCU board wired as USB2 -> this machine -> mouse.
// Movement is always injected relative (km.move); the MCU adds it to the
// physical mouse, so no absolute positioning command is ever issued.
class MakcuDevice {
public:
    MakcuDevice() = default;
    ~MakcuDevice();

    MakcuDevice(const MakcuDevice&) = delete;
    MakcuDevice& operator=(const MakcuDevice&) = delete;

    // port: "COM7" or "AUTO" to probe every enumerated port.
    bool Connect(const std::string& port, int baud, std::string* error);
    void Disconnect();
    bool Connected() const { return connected_.load(); }

    std::string Version() const;
    // Baud rate actually negotiated, or 0 when disconnected. AUTO may fall
    // back from 4000000 to 115200; the UI shows the effective rate.
    int Baud() const { return baud_.load(); }
    bool Send(const std::string& cmd);
    uint8_t Buttons() const;

    // Synchronous km.isdown("key") query. Returns false on timeout: the caller
    // then falls back to local input polling.
    bool QueryIsDown(const char* key, int timeout_ms, bool* out);

    static std::vector<std::string> EnumeratePorts();

    void* Handle() const { return handle_.load(); }

private:
    bool TryOpenAt(const std::string& port, int baud, std::string* version);
    void ReaderLoop();
    bool WriteRaw(const std::string& data);
    void HandleLine(const std::string& line);

    std::atomic<void*> handle_{ nullptr };   // HANDLE, kept opaque in this header
    std::atomic<bool> connected_{ false };
    std::atomic<bool> stop_{ false };
    std::atomic<int> baud_{ 0 };
    std::thread reader_;
    mutable std::mutex write_mu_;
    mutable std::mutex buttons_mu_;
    mutable std::mutex version_mu_;
    std::string version_;
    std::string port_name_;
    makcu::ButtonMaskParser parser_;
    uint8_t buttons_ = 0;

    // isdown replies: the protocol answers with a bare result, so only one query
    // may be in flight and a timed-out reply must be drained before the next.
    mutable std::mutex isdown_mu_;
    std::condition_variable isdown_cv_;
    makcu::IsDownGate isdown_gate_;
    bool isdown_valid_ = false;
    bool isdown_value_ = false;
    std::string line_buf_;
};

} // namespace cb
