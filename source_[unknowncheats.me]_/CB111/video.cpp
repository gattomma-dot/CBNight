#include "video.hpp"

#include <algorithm>
#include <chrono>

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include "mjpeg_reassembler.hpp"

using Microsoft::WRL::ComPtr;

namespace {

int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

bool EnsureWinsock(std::string* error) {
    static std::once_flag once;
    static bool ok = false;
    std::call_once(once, [] {
        WSADATA wsa{};
        ok = WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    });
    if (!ok && error) *error = "WSAStartup failed";
    return ok;
}

std::string WsaErrorText(int code) {
    char buf[256] = {};
    const DWORD got = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                     nullptr, static_cast<DWORD>(code), 0, buf,
                                     static_cast<DWORD>(sizeof(buf)), nullptr);
    std::string text;
    if (got > 0) text.assign(buf, got);
    while (!text.empty() &&
           (text.back() == '\r' || text.back() == '\n' || text.back() == ' '))
        text.pop_back();
    return text;
}

std::string BindErrorMessage(const std::string& ip, int port, int code) {
    const std::string shown = (ip.empty() || ip == "0.0.0.0") ? "0.0.0.0" : ip;
    std::string out = "bind " + shown + ":" + std::to_string(port) +
                      " failed (WSA " + std::to_string(code) + ")";
    switch (code) {
    case WSAEADDRINUSE:
        out += ": port already used by another app or a second CB instance";
        break;
    case WSAEADDRNOTAVAIL:
        out += ": this IP is not assigned to PC2";
        break;
    case WSAEACCES:
        out += ": port reserved/excluded or blocked; try another port";
        break;
    default: {
        const std::string detail = WsaErrorText(code);
        if (!detail.empty()) out += ": " + detail;
        break;
    }
    }
    return out;
}

int DivisorForScale(int scale) {
    switch (scale) {
    case 0: return 8;
    case 1: return 4;
    case 2: return 2;
    default: return 1;
    }
}

UINT ScaledExtent(UINT value, int divisor) {
    if (divisor <= 1) return value;
    const UINT scaled = value / static_cast<UINT>(divisor);
    return scaled > 0 ? scaled : 1;
}

bool DecodeJpeg(IWICImagingFactory* factory, const std::vector<uint8_t>& jpeg,
                int divisor, Frame& out) {
    if (!factory || jpeg.empty()) return false;

    ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(&stream))) return false;
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(jpeg.data()),
                                            static_cast<DWORD>(jpeg.size()))))
        return false;

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr,
                                                WICDecodeMetadataCacheOnDemand, &decoder)))
        return false;

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) return false;

    UINT width = 0, height = 0;
    if (FAILED(frame->GetSize(&width, &height)) || width == 0 || height == 0) return false;

    // Preferred path: let the JPEG decoder scale during IDCT, converting to
    // BGRA in the same pass so no full-size intermediate is ever allocated.
    ComPtr<IWICBitmapSourceTransform> transform;
    if (SUCCEEDED(frame->QueryInterface(IID_PPV_ARGS(&transform)))) {
        UINT target_w = ScaledExtent(width, divisor);
        UINT target_h = ScaledExtent(height, divisor);
        if (SUCCEEDED(transform->GetClosestSize(&target_w, &target_h)) &&
            target_w > 0 && target_h > 0) {
            WICPixelFormatGUID out_format = GUID_WICPixelFormat32bppBGRA;
            out.width = static_cast<int>(target_w);
            out.height = static_cast<int>(target_h);
            out.stride = static_cast<int>(target_w) * 4;
            out.bgra.assign(static_cast<size_t>(out.stride) * target_h, 255);
            const HRESULT hr = transform->CopyPixels(
                nullptr, target_w, target_h, &out_format, WICBitmapTransformRotate0,
                static_cast<UINT>(out.stride), static_cast<UINT>(out.bgra.size()),
                out.bgra.data());
            if (SUCCEEDED(hr)) return true;
            out.bgra.clear();
        }
    }

    // Fallback: full-size decode to BGRA, then WIC scaler.
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter))) return false;
    if (FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA,
                                     WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom)))
        return false;

    UINT target_w = ScaledExtent(width, divisor);
    UINT target_h = ScaledExtent(height, divisor);
    out.width = static_cast<int>(target_w);
    out.height = static_cast<int>(target_h);
    out.stride = static_cast<int>(target_w) * 4;
    out.bgra.assign(static_cast<size_t>(out.stride) * target_h, 0);

    if (divisor <= 1) {
        return SUCCEEDED(converter->CopyPixels(nullptr, static_cast<UINT>(out.stride),
                                               static_cast<UINT>(out.bgra.size()), out.bgra.data()));
    }

    ComPtr<IWICBitmapScaler> scaler;
    if (FAILED(factory->CreateBitmapScaler(&scaler))) return false;
    if (FAILED(scaler->Initialize(converter.Get(), target_w, target_h,
                                  WICBitmapInterpolationModeFant)))
        return false;
    return SUCCEEDED(scaler->CopyPixels(nullptr, static_cast<UINT>(out.stride),
                                        static_cast<UINT>(out.bgra.size()), out.bgra.data()));
}

} // namespace

VideoReceiver::~VideoReceiver() {
    Stop();
}

bool VideoReceiver::Start(const std::string& bind_ip, int port, std::string* error) {
    Stop();
    if (error) error->clear();

    if (port <= 0 || port > 65535) {
        if (error) *error = "invalid UDP port";
        return false;
    }
    if (!EnsureWinsock(error)) return false;

    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) {
        if (error) *error = "socket() failed";
        return false;
    }

    int rcvbuf = 8 * 1024 * 1024;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&rcvbuf), sizeof(rcvbuf));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<u_short>(port));
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (!bind_ip.empty() && bind_ip != "0.0.0.0") {
        if (InetPtonA(AF_INET, bind_ip.c_str(), &addr.sin_addr) != 1) {
            closesocket(s);
            if (error) *error = "invalid bind IP: " + bind_ip;
            return false;
        }
    }

    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        const int code = WSAGetLastError();
        closesocket(s);
        if (error) *error = BindErrorMessage(bind_ip, port, code);
        return false;
    }

    u_long nonblocking = 1;
    ioctlsocket(s, FIONBIO, &nonblocking);

    {
        std::lock_guard<std::mutex> lock(stats_mu_);
        stats_ = VideoStats{};
        fps_window_frames_ = 0;
        fps_window_start_ms_ = NowMs();
        fps_ = 0;
    }
    {
        std::lock_guard<std::mutex> lock(frame_mu_);
        latest_.reset();
    }
    {
        std::lock_guard<std::mutex> lock(pending_mu_);
        pending_.clear();
        has_pending_ = false;
        pending_overwrites_ = 0;
    }
    seq_.store(0);

    socket_.store(static_cast<std::uintptr_t>(s));
    stop_.store(false);
    running_.store(true);
    recv_thread_ = std::thread(&VideoReceiver::ReceiveLoop, this);
    decode_thread_ = std::thread(&VideoReceiver::DecodeLoop, this);
    return true;
}

void VideoReceiver::Stop() {
    stop_.store(true);
    pending_cv_.notify_all();

    const std::uintptr_t raw = socket_.exchange(kInvalidSocket);
    if (raw != kInvalidSocket) closesocket(static_cast<SOCKET>(raw));

    if (recv_thread_.joinable()) recv_thread_.join();
    if (decode_thread_.joinable()) decode_thread_.join();

    running_.store(false);

    {
        std::lock_guard<std::mutex> lock(pending_mu_);
        pending_.clear();
        has_pending_ = false;
    }
    {
        std::lock_guard<std::mutex> lock(frame_mu_);
        latest_.reset();
    }
}

void VideoReceiver::ReceiveLoop() {
    cb::JpegReassembler reassembler;
    char datagram[65536];
    std::vector<uint8_t> frame;

    while (!stop_.load()) {
        const std::uintptr_t raw = socket_.load();
        if (raw == kInvalidSocket) break;

        sockaddr_in from{};
        int from_len = sizeof(from);
        const int got = recvfrom(static_cast<SOCKET>(raw), datagram, sizeof(datagram), 0,
                                 reinterpret_cast<sockaddr*>(&from), &from_len);
        if (got == SOCKET_ERROR) {
            const int err = WSAGetLastError();
            if (err == WSAEWOULDBLOCK) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            if (err == WSAENOTSOCK || err == WSAEINTR) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }
        if (got <= 0) continue;

        reassembler.Feed(reinterpret_cast<const uint8_t*>(datagram), static_cast<size_t>(got));

        int published = 0;
        while (published < 4 && reassembler.Pop(frame)) {
            ++published;
            {
                std::lock_guard<std::mutex> lock(pending_mu_);
                if (has_pending_) ++pending_overwrites_;
                pending_ = std::move(frame);
                has_pending_ = true;
            }
            pending_cv_.notify_one();
        }

        std::lock_guard<std::mutex> lock(stats_mu_);
        ++stats_.packets;
        stats_.last_packet_ms = NowMs();
        char host[INET_ADDRSTRLEN] = {};
        if (inet_ntop(AF_INET, &from.sin_addr, host, sizeof(host)) != nullptr) {
            char text[64];
            std::snprintf(text, sizeof(text), "%s:%u", host,
                          static_cast<unsigned>(ntohs(from.sin_port)));
            stats_.last_packet_from = text;
        }
        stats_.skipped = reassembler.SkippedFrames() + pending_overwrites_;
        stats_.incomplete = reassembler.IncompleteFrames();
    }
}

void VideoReceiver::DecodeLoop() {
    const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool com_ready = SUCCEEDED(com_hr);

    ComPtr<IWICImagingFactory> factory;
    if (com_ready) {
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                         IID_PPV_ARGS(&factory));
    }

    std::vector<uint8_t> jpeg;
    while (!stop_.load()) {
        {
            std::unique_lock<std::mutex> lock(pending_mu_);
            pending_cv_.wait_for(lock, std::chrono::milliseconds(50),
                                 [this] { return has_pending_ || stop_.load(); });
            if (stop_.load()) break;
            if (!has_pending_) continue;
            jpeg = std::move(pending_);
            pending_.clear();
            has_pending_ = false;
        }

        if (!factory) {
            AddBadDecode();
            continue;
        }

        auto frame = std::make_shared<Frame>();
        if (!DecodeJpeg(factory.Get(), jpeg, DivisorForScale(decode_scale_.load()), *frame)) {
            AddBadDecode();
            continue;
        }

        frame->seq = seq_.fetch_add(1) + 1;
        frame->timestamp_ms = NowMs();
        UpdateFrameStats(*frame);
        Publish(frame);
    }

    // The factory is a local: release it while COM is still initialized on this
    // thread. Letting it destruct after CoUninitialize() faults in the vtable
    // call (observed as 0xC0000005 in InternalRelease).
    factory.Reset();
    if (com_ready) CoUninitialize();
}

void VideoReceiver::Publish(const FramePtr& frame) {
    std::lock_guard<std::mutex> lock(frame_mu_);
    latest_ = frame;
}

void VideoReceiver::AddBadDecode() {
    std::lock_guard<std::mutex> lock(stats_mu_);
    ++stats_.bad_decode;
}

void VideoReceiver::UpdateFrameStats(const Frame& frame) {
    std::lock_guard<std::mutex> lock(stats_mu_);
    ++stats_.frames;
    stats_.width = frame.width;
    stats_.height = frame.height;
    stats_.last_frame_ms = frame.timestamp_ms;

    ++fps_window_frames_;
    const int64_t now = NowMs();
    if (now - fps_window_start_ms_ >= 1000) {
        fps_ = fps_window_frames_;
        fps_window_frames_ = 0;
        fps_window_start_ms_ = now;
    }
}

FramePtr VideoReceiver::Latest() const {
    std::lock_guard<std::mutex> lock(frame_mu_);
    return latest_;
}

VideoStats VideoReceiver::Stats() const {
    std::lock_guard<std::mutex> lock(stats_mu_);
    VideoStats out = stats_;
    out.fps = fps_;
    return out;
}
