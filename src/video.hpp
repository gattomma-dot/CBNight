#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "frame.hpp"

struct VideoStats {
    int fps = 0;
    uint64_t frames = 0;
    uint64_t skipped = 0;               // decoded frame replaced an undecoded one
    uint64_t incomplete = 0;            // broken/truncated JPEG from the network
    uint64_t bad_decode = 0;
    uint64_t packets = 0;               // datagrams received, decoded or not
    int width = 0;
    int height = 0;
    int64_t last_frame_ms = 0;
    int64_t last_packet_ms = 0;
    std::string last_packet_from;       // "a.b.c.d:port" of the newest datagram
};

// Receives a concatenated-JPEG stream over UDP (OBS Custom Output, muxer
// `mjpeg`) and publishes the newest decoded BGRA frame. Two threads: one reads
// datagrams and reassembles frames, one decodes with WIC. The handoff keeps a
// single pending JPEG, so a slow decoder skips stale frames instead of queueing
// latency.
class VideoReceiver {
public:
    VideoReceiver() = default;
    ~VideoReceiver();

    VideoReceiver(const VideoReceiver&) = delete;
    VideoReceiver& operator=(const VideoReceiver&) = delete;

    // Idempotent: stops any previous session first.
    bool Start(const std::string& bind_ip, int port, std::string* error);
    void Stop();

    // decode_scale: 0 -> 1/8, 1 -> 1/4, 2 -> 1/2, 3 -> 1/1.
    void SetDecodeScale(int scale) { decode_scale_.store(scale); }

    FramePtr Latest() const;
    VideoStats Stats() const;
    bool Running() const { return running_.load(); }

private:
    void ReceiveLoop();
    void DecodeLoop();
    void Publish(const FramePtr& frame);
    void AddBadDecode();
    void UpdateFrameStats(const Frame& frame);

    static constexpr std::uintptr_t kInvalidSocket = static_cast<std::uintptr_t>(~0ull);

    std::atomic<bool> running_{ false };
    std::atomic<bool> stop_{ false };
    std::atomic<std::uintptr_t> socket_{ kInvalidSocket };
    std::thread recv_thread_;
    std::thread decode_thread_;
    std::atomic<int> decode_scale_{ 2 };

    // Single-slot handoff between the receive and decode threads.
    std::mutex pending_mu_;
    std::condition_variable pending_cv_;
    std::vector<uint8_t> pending_;
    bool has_pending_ = false;
    uint64_t pending_overwrites_ = 0;

    // Newest published frame; readers never wait on decode.
    mutable std::mutex frame_mu_;
    FramePtr latest_;
    std::atomic<uint64_t> seq_{ 0 };

    // Statistics.
    mutable std::mutex stats_mu_;
    VideoStats stats_;
    int fps_window_frames_ = 0;
    int64_t fps_window_start_ms_ = 0;
    int fps_ = 0;
};
