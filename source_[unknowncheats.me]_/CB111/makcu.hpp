#pragma once
#include <atomic>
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
    bool Send(const std::string& cmd);
    uint8_t Buttons() const;

    static std::vector<std::string> EnumeratePorts();

private:
    bool TryOpenAt(const std::string& port, int baud, std::string* version);
    void ReaderLoop();
    bool WriteRaw(const std::string& data);

    void* handle_ = nullptr;            // HANDLE, kept opaque in this header
    std::atomic<bool> connected_{ false };
    std::atomic<bool> stop_{ false };
    std::thread reader_;
    mutable std::mutex write_mu_;
    mutable std::mutex buttons_mu_;
    mutable std::mutex version_mu_;
    std::string version_;
    std::string port_name_;
    makcu::ButtonMaskParser parser_;
    uint8_t buttons_ = 0;
};

} // namespace cb
