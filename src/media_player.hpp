// media_player.hpp —— 课件内嵌音视频的解码播放（不依赖 libobs）
//
// 思路和 net_source 一致：不自己写解码器，开 ffmpeg 子进程吐原始数据。
// 区别在于这里是**本地文件 + 页内时间轴**，所以要能 seek（-ss）、限长（-t）、
// 并且按实时速率出帧（-re），让"最新一帧"天然就是当前时刻该显示的画面。
//
// 视频：解码线程 → 双缓冲最新帧；渲染线程 fetch() 不阻塞。
// 音频：解码线程 → 每 1024 帧回调一次，由插件层推给 obs_source_output_audio。
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace hht {

struct VideoFrame {
    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
    uint64_t seq = 0;  // 递增；变化即"有新帧"
};

class FfVideoPlayer {
public:
    // now_ns 由插件层注入 os_gettime_ns（hht 库不引 libobs），仅用于日志计时
    explicit FfVideoPlayer(uint64_t (*now_ns)() = nullptr) : now_ns_(now_ns) {}
    ~FfVideoPlayer() { close(); }
    FfVideoPlayer(const FfVideoPlayer &) = delete;
    FfVideoPlayer &operator=(const FfVideoPlayer &) = delete;

    bool open(const std::string &file, double start_sec, double max_sec, int w, int h, int fps);
    void close();
    bool is_open() const { return open_.load(); }

    // 取最新帧（不阻塞）。返回 true 表示取到了比上次更新的帧
    bool fetch(VideoFrame &out);
    // 暂停/继续解码（放映暂停时用）
    void set_paused(bool paused);
    // 丢弃已缓存的新帧，强制下一次 fetch 拿到当前帧（换页时用）
    void reset_seq() { seen_seq_ = 0; }

    int width() const { return w_; }
    int height() const { return h_; }
    const std::string &last_error() const { return err_; }
    const std::string &cmdline() const { return cmd_; }

private:
    void loop();
    uint64_t (*now_ns_)() = nullptr;
    void *proc_ = nullptr;  // Proc*（定义在 .cpp，避免头文件暴露 posix 细节）
    std::atomic<bool> open_{false}, stop_{false};
    std::thread th_;
    std::mutex mx_;
    VideoFrame latest_;
    uint64_t seen_seq_ = 0;
    int w_ = 0, h_ = 0, fps_ = 30;
    std::string err_, cmd_;
};

class FfAudioPlayer {
public:
    // nframes 个采样点、ch 声道、float 交织；ts_ns 为该块首采样的时间戳
    using Cb = std::function<void(const float *interleaved, int nframes, int ch, uint64_t ts_ns)>;

    explicit FfAudioPlayer(uint64_t (*now_ns)() = nullptr) : now_ns_(now_ns) {}
    ~FfAudioPlayer() { close(); }
    FfAudioPlayer(const FfAudioPlayer &) = delete;
    FfAudioPlayer &operator=(const FfAudioPlayer &) = delete;

    bool open(const std::string &file, double start_sec, double max_sec, Cb cb);
    void close();
    void set_paused(bool paused);
    bool is_open() const { return open_.load(); }
    const std::string &last_error() const { return err_; }
    const std::string &cmdline() const { return cmd_; }

private:
    void loop();
    uint64_t (*now_ns_)() = nullptr;
    void *proc_ = nullptr;
    std::atomic<bool> open_{false}, stop_{false};
    std::thread th_;
    Cb cb_;
    std::string err_, cmd_;
};

// 探测媒体时长（秒）；失败返回 -1。用于把"视频页"的停留时长改成视频长度
double probe_duration_sec(const std::string &file);

}  // namespace hht
