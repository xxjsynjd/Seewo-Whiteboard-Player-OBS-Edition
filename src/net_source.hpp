// net_source.hpp —— 网络投屏接收（不依赖 libobs）
//
// 目标：让 OBS 插件自己当一个"投屏接收端"，手机/平板把画面推过来，
// 插件直接出纹理。不经过任何厂商的 PC 客户端。
//
// 做法：不是自己写 H.264/RTSP 协议栈（那是重造 ffmpeg），
// 而是开一个 ffmpeg 子进程把流解成 rgba 原始帧，从管道读。
// 这样 RTSP / RTMP / MJPEG / UDP-TS / TCP-TS / 本地文件 全都通吃，
// 依赖只有一个 ffmpeg 可执行文件。
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace hht {

class NetStream {
public:
    NetStream() = default;
    ~NetStream() { close(); }
    NetStream(const NetStream &) = delete;
    NetStream &operator=(const NetStream &) = delete;

    // url 例：
    //   udp://0.0.0.0:9999          （手机 udp 推 TS）
    //   tcp://0.0.0.0:9999?listen=1 （手机 tcp 连过来）
    //   http://手机IP:8080/video    （MJPEG）
    //   rtmp://...  rtsp://...
    bool open(const std::string &url, int w, int h, int fps);
    void close();
    bool is_open() const { return p_ != nullptr; }

    // 阻塞读满一帧；返回 false 表示流断/进程退出
    bool read_frame();
    const uint8_t *rgba() const { return buf_.data(); }
    int width() const { return w_; }
    int height() const { return h_; }
    const std::string &last_error() const { return err_; }

    // 命令行预览用：把 ffmpeg 的 stderr 留下来，便于排查"黑屏但没报错"
    const std::string &cmdline() const { return cmd_; }
    const std::string &log_path() const { return log_; }

private:
    FILE *p_ = nullptr;
    int w_ = 0, h_ = 0, fps_ = 30;
    std::vector<uint8_t> buf_;
    std::string err_, cmd_, log_;
};

// 探测 ffmpeg 是否可用（插件初始化时给用户一个明确提示，而不是静默黑屏）
bool ffmpeg_available(std::string *version);

}  // namespace hht
