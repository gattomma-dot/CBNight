// MJPEG-over-UDP test sender: encodes moving purple-blob frames with WIC and
// sends them the way OBS Custom Output (muxer `mjpeg`) does. Use it to verify
// the video pipeline without PC1 or OBS.
//
// Usage: fake_sender.exe <ip> <port> [width] [height]

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace {

constexpr size_t kDatagramBytes = 1472;

void DrawFrame(std::vector<uint8_t>& bgr, int width, int height, double t) {
    const size_t pixels = static_cast<size_t>(width) * height;
    for (size_t i = 0; i < pixels; ++i) {
        bgr[i * 3 + 0] = 26;    // B
        bgr[i * 3 + 1] = 26;    // G
        bgr[i * 3 + 2] = 32;    // R
    }

    const int cx = width / 2 + static_cast<int>(200.0 * std::sin(t));
    const int cy = height / 2 + static_cast<int>(200.0 * std::cos(t));
    const int half = 12;        // 24x24 blob

    for (int y = cy - half; y < cy + half; ++y) {
        if (y < 0 || y >= height) continue;
        for (int x = cx - half; x < cx + half; ++x) {
            if (x < 0 || x >= width) continue;
            uint8_t* px = bgr.data() + (static_cast<size_t>(y) * width + static_cast<size_t>(x)) * 3;
            px[0] = 255;        // B
            px[1] = 90;         // G
            px[2] = 160;        // R
        }
    }
}

bool EncodeJpeg(IWICImagingFactory* factory, const std::vector<uint8_t>& bgr,
                int width, int height, std::vector<uint8_t>& jpeg) {
    ComPtr<IStream> stream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return false;

    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder))) return false;
    if (FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;

    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> properties;
    if (FAILED(encoder->CreateNewFrame(&frame, &properties))) return false;
    if (FAILED(frame->Initialize(properties.Get()))) return false;

    if (FAILED(frame->SetSize(static_cast<UINT>(width), static_cast<UINT>(height)))) return false;
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    if (FAILED(frame->SetPixelFormat(&format))) return false;
    if (!IsEqualGUID(format, GUID_WICPixelFormat24bppBGR)) return false;

    const UINT stride = static_cast<UINT>(width) * 3;
    if (FAILED(frame->WritePixels(static_cast<UINT>(height), stride,
                                  static_cast<UINT>(bgr.size()),
                                  const_cast<BYTE*>(bgr.data()))))
        return false;
    if (FAILED(frame->Commit())) return false;
    if (FAILED(encoder->Commit())) return false;

    STATSTG stat{};
    if (FAILED(stream->Stat(&stat, STATFLAG_NONAME))) return false;
    const ULONG size = static_cast<ULONG>(stat.cbSize.QuadPart);
    if (size == 0) return false;

    HGLOBAL memory = nullptr;
    if (FAILED(GetHGlobalFromStream(stream.Get(), &memory)) || !memory) return false;
    const void* data = GlobalLock(memory);
    if (!data) return false;
    jpeg.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
    GlobalUnlock(memory);
    return true;
}

} // namespace

int main(int argc, char** argv) {
    const char* ip = argc > 1 ? argv[1] : "127.0.0.1";
    const int port = argc > 2 ? std::atoi(argv[2]) : 1234;
    const int width = argc > 3 ? std::atoi(argv[3]) : 1280;
    const int height = argc > 4 ? std::atoi(argv[4]) : 720;

    if (port <= 0 || port > 65535 || width < 16 || height < 16) {
        std::printf("usage: fake_sender.exe <ip> <port> [width] [height]\n");
        return 1;
    }

    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::printf("WSAStartup failed\n");
        return 1;
    }

    SOCKET socket_handle = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (socket_handle == INVALID_SOCKET) {
        std::printf("socket() failed\n");
        WSACleanup();
        return 1;
    }

    sockaddr_in target{};
    target.sin_family = AF_INET;
    target.sin_port = htons(static_cast<u_short>(port));
    if (InetPtonA(AF_INET, ip, &target.sin_addr) != 1) {
        std::printf("invalid ip: %s\n", ip);
        closesocket(socket_handle);
        WSACleanup();
        return 1;
    }

    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
        std::printf("CoInitializeEx failed\n");
        closesocket(socket_handle);
        WSACleanup();
        return 1;
    }

    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory)))) {
        std::printf("WIC factory failed\n");
        CoUninitialize();
        closesocket(socket_handle);
        WSACleanup();
        return 1;
    }

    std::vector<uint8_t> bgr(static_cast<size_t>(width) * height * 3);
    std::vector<uint8_t> jpeg;
    const auto start = std::chrono::steady_clock::now();
    auto next = start;
    auto second = start;
    int frames = 0;
    size_t last_frame_bytes = 0;

    std::printf("sending %dx%d MJPEG to %s:%d\n", width, height, ip, port);

    for (;;) {
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        DrawFrame(bgr, width, height, seconds * 1.6);

        if (!EncodeJpeg(factory.Get(), bgr, width, height, jpeg)) {
            std::printf("jpeg encode failed\n");
            break;
        }
        last_frame_bytes = jpeg.size();

        size_t offset = 0;
        while (offset < jpeg.size()) {
            const size_t chunk = (std::min)(kDatagramBytes, jpeg.size() - offset);
            sendto(socket_handle, reinterpret_cast<const char*>(jpeg.data() + offset),
                   static_cast<int>(chunk), 0, reinterpret_cast<sockaddr*>(&target), sizeof(target));
            offset += chunk;
        }
        ++frames;

        const auto now = std::chrono::steady_clock::now();
        if (now - second >= std::chrono::seconds(1)) {
            std::printf("%d fps, last frame %zu bytes\n", frames, last_frame_bytes);
            frames = 0;
            second = now;
        }

        next += std::chrono::milliseconds(16);
        std::this_thread::sleep_until(next);
        if (std::chrono::steady_clock::now() > next + std::chrono::milliseconds(250))
            next = std::chrono::steady_clock::now();   // resume after a stall
    }

    factory.Reset();
    CoUninitialize();
    closesocket(socket_handle);
    WSACleanup();
    return 0;
}
