// media_player.cpp —— 内嵌音视频解码（ffmpeg 子进程）
#include "media_player.hpp"

#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <chrono>
#include <cstring>
#include <thread>

#if !defined(_WIN32)
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace hht {

namespace {

// Windows 没有 /dev/null 也没有 popen：cmd 用 NUL，函数名带下划线
#if defined(_WIN32)
#define POPEN _popen
#define PCLOSE _pclose
#define NULL_DEV "2>NUL"
#else
#define POPEN popen
#define PCLOSE pclose
#define NULL_DEV "2>/dev/null"
#endif

std::string shell_quote(const std::string &s) {
#ifdef _WIN32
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

std::string num(double v) {
    char b[64];
    snprintf(b, sizeof(b), "%.3f", v < 0 ? 0.0 : v);
    return b;
}

// ── 子进程管道 ────────────────────────────────────────────────
// 不用 popen：popen 拿不到 pid，close 时只能靠子进程自己因 EPIPE 退出，
// 遇到 -re 睡眠中的 ffmpeg 可能会卡住渲染/音频线程。这里自己 fork，
// 关闭时直接 SIGKILL + waitpid，读端一断线程立刻醒来。
class Proc {
public:
    ~Proc() { kill_tree(); }
    bool spawn(const std::string &cmd) {
        cmd_ = cmd;
#if !defined(_WIN32)
        int fds[2];
        if (pipe(fds) != 0) return false;
        pid_t p = fork();
        if (p < 0) {
            ::close(fds[0]);
            ::close(fds[1]);
            return false;
        }
        if (p == 0) {
            // 子进程：stdout 接到管道，stdin 断掉
            dup2(fds[1], STDOUT_FILENO);
            int devnull = ::open("/dev/null", O_RDONLY);
            if (devnull >= 0) dup2(devnull, STDIN_FILENO);
            ::close(fds[0]);
            ::close(fds[1]);
            execlp("sh", "sh", "-c", (std::string("exec ") + cmd).c_str(), (char *)nullptr);
            _exit(127);
        }
        ::close(fds[1]);
        pid_ = p;
        fd_ = fds[0];
        return true;
#else
        p_ = _popen(cmd.c_str(), "rb");
        return p_ != nullptr;
#endif
    }
    // 读满 n 字节；返回实际读到的字节（0 表示 EOF，<0 出错）
    long read_all(void *buf, size_t n) {
        size_t got = 0;
#if !defined(_WIN32)
        while (got < n) {
            ssize_t r = ::read(fd_, (char *)buf + got, n - got);
            if (r == 0) break;
            if (r < 0) {
                if (errno == EINTR) continue;
                return -1;
            }
            got += (size_t)r;
        }
#else
        while (paused_.load() && !closing_.load())
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        if (closing_.load()) return 0;
        got = std::fread(buf, 1, n, p_);
#endif
        return (long)got;
    }
    // 暂停/继续：直接给解码进程发 SIGSTOP/SIGCONT（要配合 exec 使用，见 spawn）
    void signal_proc(int sig) {
#if !defined(_WIN32)
        if (pid_ > 0) ::kill(pid_, sig);
#else
        // Windows 没有 SIGSTOP：靠"停止读管道"让 ffmpeg 阻塞在写入上，
        // CPU 不空转；恢复后管道里最多残留 ~0.2 s 音频。
        paused_.store(sig == 1);
#endif
    }
    void kill_tree() {
#if !defined(_WIN32)
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
        if (pid_ > 0) {
            ::kill(pid_, SIGKILL);
            int st = 0;
            ::waitpid(pid_, &st, 0);
            pid_ = -1;
        }
#else
        closing_.store(true);
        paused_.store(false);
        if (p_) {
            _pclose(p_);
            p_ = nullptr;
        }
#endif
    }

private:
    std::string cmd_;
#if !defined(_WIN32)
    pid_t pid_ = -1;
    int fd_ = -1;
#else
    std::atomic<bool> paused_{false};
    std::atomic<bool> closing_{false};
    FILE *p_ = nullptr;
#endif
};

}  // namespace

// ───────────────────────── 时长探测 ─────────────────────────

double probe_duration_sec(const std::string &file) {
    std::string cmd = "ffprobe -v error -show_entries format=duration -of csv=p=0 " +
                      shell_quote(file) + " " NULL_DEV;
    FILE *f = POPEN(cmd.c_str(), "r");
    if (!f) return -1.0;
    char line[128] = {0};
    double d = -1.0;
    if (fgets(line, sizeof(line), f)) d = atof(line);
    PCLOSE(f);
    return d > 0 ? d : -1.0;
}

// ───────────────────────── 视频 ─────────────────────────

bool FfVideoPlayer::open(const std::string &file, double start_sec, double max_sec, int w, int h,
                         int fps) {
    close();
    err_.clear();
    if (file.empty()) {
        err_ = "媒体文件为空";
        return false;
    }
    if (w <= 0 || h <= 0) {
        err_ = "视频区域尺寸非法";
        return false;
    }
    w_ = w;
    h_ = h;
    fps_ = fps > 0 ? fps : 30;

    // -re：按实时速率吐帧，保证"最新一帧"就是当前时刻该显示的画面
    // fps=N,scale=W:H：统一帧率与尺寸，渲染侧每 tick 取一帧即可对齐时间轴
    std::string cmd = "ffmpeg -hide_banner -loglevel error -nostdin -re " +
                      (start_sec > 0.01 ? "-ss " + num(start_sec) + " " : std::string()) +
                      "-i " + shell_quote(file) + " " +
                      (max_sec > 0.01 ? "-t " + num(max_sec) + " " : std::string()) +
                      "-an -sn -dn -vf \"fps=" + std::to_string(fps_) + ",scale=" +
                      std::to_string(w_) + ":" + std::to_string(h_) +
                      ":flags=bilinear\" -pix_fmt rgba -f rawvideo - " NULL_DEV;
    cmd_ = cmd;

    auto *pr = new Proc();
    if (!pr->spawn(cmd)) {
        delete pr;
        err_ = "无法启动 ffmpeg（视频）";
        return false;
    }
    proc_ = pr;

    const size_t bytes = (size_t)w_ * (size_t)h_ * 4;
    {
        std::lock_guard<std::mutex> lk(mx_);
        latest_.rgba.assign(bytes, 0);
        latest_.w = w_;
        latest_.h = h_;
        latest_.seq = 0;
    }
    seen_seq_ = 0;
    stop_ = false;
    open_ = true;
    th_ = std::thread([this] { loop(); });
    return true;
}

void FfVideoPlayer::loop() {
    const size_t bytes = (size_t)w_ * (size_t)h_ * 4;
    std::vector<uint8_t> tmp(bytes);
    auto *pr = (Proc *)proc_;
    while (!stop_.load()) {
        long n = pr->read_all(tmp.data(), bytes);
        if (n <= 0) break;
        if ((size_t)n < bytes) break;  // 半帧：收尾
        std::lock_guard<std::mutex> lk(mx_);
        std::swap(latest_.rgba, tmp);
        latest_.seq++;
    }
    open_ = false;
}

bool FfVideoPlayer::fetch(VideoFrame &out) {
    std::lock_guard<std::mutex> lk(mx_);
    if (latest_.seq == seen_seq_ || latest_.rgba.empty()) return false;
    if (out.rgba.size() != latest_.rgba.size()) out.rgba.resize(latest_.rgba.size());
    std::memcpy(out.rgba.data(), latest_.rgba.data(), latest_.rgba.size());
    out.w = latest_.w;
    out.h = latest_.h;
    out.seq = latest_.seq;
    seen_seq_ = latest_.seq;
    return true;
}

void FfVideoPlayer::set_paused(bool paused) {
#if !defined(_WIN32)
    if (proc_) ((Proc *)proc_)->signal_proc(paused ? SIGSTOP : SIGCONT);
#else
    if (proc_) ((Proc *)proc_)->signal_proc(paused ? 1 : 0);
#endif
}

void FfVideoPlayer::close() {
    if (!open_.load() && !proc_) return;
    stop_ = true;
    // 顺序很关键：先关读端+杀子进程让阻塞的 read 返回，再 join，最后才 delete。
    // 先 delete 再 join 会让读线程拿着已释放的 Proc* 继续 read_all → 段错误（实测崩过一次）。
    if (proc_) ((Proc *)proc_)->kill_tree();
    if (th_.joinable()) th_.join();
    if (proc_) {
        delete (Proc *)proc_;
        proc_ = nullptr;
    }
    open_ = false;
    std::lock_guard<std::mutex> lk(mx_);
    latest_.rgba.clear();
    latest_.seq = 0;
    seen_seq_ = 0;
}

// ───────────────────────── 音频 ─────────────────────────

bool FfAudioPlayer::open(const std::string &file, double start_sec, double max_sec, Cb cb) {
    close();
    err_.clear();
    if (file.empty() || !cb) {
        err_ = "音频参数无效";
        return false;
    }
    cb_ = std::move(cb);

    std::string cmd = "ffmpeg -hide_banner -loglevel error -nostdin -re " +
                      (start_sec > 0.01 ? "-ss " + num(start_sec) + " " : std::string()) +
                      "-i " + shell_quote(file) + " " +
                      (max_sec > 0.01 ? "-t " + num(max_sec) + " " : std::string()) +
                      "-vn -sn -dn -ac 2 -ar 48000 -f f32le - 2>/dev/null";
    cmd_ = cmd;

    auto *pr = new Proc();
    if (!pr->spawn(cmd)) {
        delete pr;
        err_ = "无法启动 ffmpeg（音频）";
        return false;
    }
    proc_ = pr;
    stop_ = false;
    open_ = true;
    th_ = std::thread([this] { loop(); });
    return true;
}

void FfAudioPlayer::loop() {
    const int kFrames = 1024;
    const int kCh = 2;
    std::vector<float> buf((size_t)kFrames * kCh);
    auto *pr = (Proc *)proc_;
    uint64_t total = 0;
    uint64_t t0 = now_ns_ ? now_ns_() : 0;
    while (!stop_.load()) {
        long n = pr->read_all(buf.data(), buf.size() * sizeof(float));
        if (n <= 0) break;
        int frames = (int)((size_t)n / sizeof(float) / kCh);
        if (frames <= 0) break;
        uint64_t ts = t0 + (uint64_t)((double)total * 1e9 / 48000.0);
        cb_(buf.data(), frames, kCh, ts);
        total += (uint64_t)frames;
        if (frames < kFrames) break;
    }
    open_ = false;
}

void FfAudioPlayer::set_paused(bool paused) {
#if !defined(_WIN32)
    if (proc_) ((Proc *)proc_)->signal_proc(paused ? SIGSTOP : SIGCONT);
#else
    if (proc_) ((Proc *)proc_)->signal_proc(paused ? 1 : 0);
#endif
}

void FfAudioPlayer::close() {
    if (!open_.load() && !proc_) return;
    stop_ = true;
    if (proc_) ((Proc *)proc_)->kill_tree();
    if (th_.joinable()) th_.join();
    if (proc_) {
        delete (Proc *)proc_;
        proc_ = nullptr;
    }
    open_ = false;
}

}  // namespace hht
