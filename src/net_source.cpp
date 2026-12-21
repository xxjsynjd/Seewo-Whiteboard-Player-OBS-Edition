// net_source.cpp —— 网络投屏接收实现
#include "net_source.hpp"

#include <cstdlib>
#include <cstring>
#include <cerrno>

#ifdef _WIN32
#define POPEN _popen
#define PCLOSE _pclose
#define PMODE_R "rb"
#else
#define POPEN popen
#define PCLOSE pclose
// 注意：POSIX 的 popen 只接受 "r"/"w"，传 "rb" 会直接 EINVAL 返回 NULL
#define PMODE_R "r"
#endif

namespace hht {

static std::string shell_quote(const std::string &s) {
#ifdef _WIN32
    // cmd.exe：整体加双引号，内部双引号翻倍
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += "\\\"";
        else out += c;
    }
    out += "\"";
    return out;
#else
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    out += "'";
    return out;
#endif
}

bool ffmpeg_available(std::string *version) {
    FILE *f = POPEN("ffmpeg -version 2>&1", "r");
    if (!f) { if (version) version->clear(); return false; }
    char line[512] = {0};
    bool ok = false;
    if (fgets(line, sizeof(line), f)) {
        ok = std::strstr(line, "ffmpeg version") != nullptr;
        if (version) *version = line;
        // 排空，避免 pclose 阻塞
        while (fgets(line, sizeof(line), f)) {}
    }
    PCLOSE(f);
    return ok;
}

void NetStream::close() {
    if (p_) { PCLOSE(p_); p_ = nullptr; }
    buf_.clear();
}

bool NetStream::open(const std::string &url, int w, int h, int fps) {
    close();
    err_.clear();
    if (url.empty()) { err_ = "地址为空"; return false; }
    if (w <= 0 || h <= 0) { err_ = "分辨率无效"; return false; }
    w_ = w; h_ = h; fps_ = fps > 0 ? fps : 30;

    // 关键：低延迟参数 + 直接吐 rawvideo，解码在 ffmpeg 里完成
    // -fflags nobuffer / -flags low_delay：不为追平时间戳攒帧
    // -probesize / -analyzeduration：缩短开流探测，手机推流能更快出第一帧
    std::string cmd = "ffmpeg -hide_banner -loglevel warning -nostdin "
                      "-fflags nobuffer -flags low_delay "
                      "-probesize 500000 -analyzeduration 300000 "
                      "-i " + shell_quote(url) + " "
                      "-an -sn -dn "
                      "-vf scale=" + std::to_string(w) + ":" + std::to_string(h) +
                      ":flags=bilinear "
                      "-pix_fmt rgba -f rawvideo -";
    cmd_ = cmd;

    errno = 0;
    p_ = POPEN(cmd.c_str(), PMODE_R);
    if (!p_) {
        err_ = std::string("无法启动 ffmpeg: ") + std::strerror(errno);
        return false;
    }

    buf_.resize((size_t)w_ * (size_t)h_ * 4);
    return true;
}

bool NetStream::read_frame() {
    if (!p_ || buf_.empty()) return false;
    size_t want = buf_.size(), got = 0;
    uint8_t *dst = buf_.data();
    while (got < want) {
        size_t n = fread(dst + got, 1, want - got, p_);
        if (n == 0) {
            if (feof(p_)) err_ = "流已结束";
            else err_ = "读取失败（地址不可达或格式不支持）";
            return false;
        }
        got += n;
    }
    return true;
}

}  // namespace hht
