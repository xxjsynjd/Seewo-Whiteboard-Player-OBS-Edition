// deck.hpp —— 幻灯片型课件（PowerPoint / 希沃白板等）的帧序列读取
//
// 这类格式没法在插件里现场排版，统一由外部工具（tools/make_deck.py）转成
// 一个 xxx.deck 目录：
//     xxx.deck/
//       manifest.json   {"title":..., "w":..., "h":..., "pages":[{"img":"001.png","ms":5000}, ...]}
//       001.png 002.png ...
// 插件只负责读帧 + 按时间轴播放，转换与运行时解耦。
#pragma once
#include <string>
#include <vector>

#include "enbx_anim.hpp"
#include "hht_core.hpp"

namespace hht {

// 页内媒体（目前只有 .enbx 会填）：把嵌进课件的音视频真正播出来
struct DeckMedia {
    bool has_video = false;
    std::string video_file;   // 已抽到磁盘的绝对路径
    float vx = 0, vy = 0, vw = 0, vh = 0;  // 页内矩形（1280x720 坐标系）
    float clip_ms = 0;        // 从媒体第几毫秒开始播
    float video_ms = 0;       // 媒体总时长

    bool has_audio = false;
    std::string audio_file;
    float a_clip_ms = 0;
    float audio_ms = 0;
    float volume = 1.0f;

    bool autoplay = false;  // 课件里 ElementBehavior/IsAutoPlay
    bool loop = false;      // ElementBehavior/IsLoopPlay

    bool any() const { return has_video || has_audio; }
};

// 一个"动画元素"当前该画成什么样。由插件层按课件动画的时间轴算出来，
// 交给 compose_page() 合成；这里只描述结果，不关心是哪种动画。
struct PatchState {
    bool visible = true;   // false = 完全不画（动画还没放行）
    float alpha = 1.f;     // 0..1
    float dx = 0.f, dy = 0.f;   // 平移（页坐标）
    float sx = 1.f, sy = 1.f;   // 缩放
    float rot = 0.f;            // 旋转角度（度），绕元素中心
    float reveal = 1.f;         // 0..1，条带揭示进度（1 = 全显示）
    int reveal_dir = 0;         // 0 横向(逐行) 1 纵向(逐列)
};

struct DeckPage {
    Image img;
    float ms = 5000.f;  // 该页停留时长
    DeckMedia media;    // 页内音视频（可选）

    // 转场与对象动画（只有 .enbx 会填）
    int trans = TRANS_NONE;
    uint32_t bg = 0xFFFFFFFFu;
    std::vector<AnimPatch> patches;
    mutable std::vector<Image> patch_img;  // 裁出来的元素图，惰性生成
    mutable Image backdrop;                // 挖掉动画元素后的底图，惰性生成
    bool animated() const { return !patches.empty(); }
};

struct Deck {
    std::string title;
    std::string source;  // 原始文件名，用于界面上显示
    int w = 0, h = 0;
    std::vector<DeckPage> pages;

    float duration() const {
        float t = 0.f;
        for (auto &p : pages) t += p.ms;
        return t;
    }
    // 给定时间返回页号与该页已停留时间
    int page_at(float t, float *localMs = nullptr) const;
};

// dir 指向 xxx.deck 目录
bool load_deck(const char *dir, Deck &out, std::string &err);

// 判断某个路径是不是 deck 目录（含 manifest.json）
bool is_deck_dir(const char *path);

// 判断路径是不是希沃白板课件（.enbx）
bool is_enbx(const char *path);

// 直接读 .enbx：明文 ZIP，逐页抽 SlideThumbnails/*.png 当帧；
// 页内 Audio/Video 元素会被抽到 cache_root（空则 $HOME/.cache/obs-hht）并挂到对应页
bool load_enbx(const char *path, Deck &out, std::string &err, const char *cache_root = nullptr);

// 把 deck 在时刻 ms（毫秒）的画面等比铺到 outW×outH（黑边居中）
bool render_deck(const Deck &deck, float ms, int outW, int outH, Image &out, std::string &err);

// 页内动画的时间轴状态（放映时由交互层推进）
struct AnimTimeline {
    int released = 0;               // 已经放行的 patch 数
    std::vector<float> start_ms;    // 每个 patch 的开始时刻（页内毫秒），-1 = 还没放行
};

// 进入某一页：重置时间轴，并自动起播开头那些"同时/之后"的动画（遇到第一个点击动画停下）
void anim_reset(const DeckPage &p, AnimTimeline &tl);
// 放行下一次点击动画。返回 true 表示这次点击被动画吃掉了（不该翻页）
bool anim_advance(const DeckPage &p, AnimTimeline &tl, float now_ms);
// 是否还有动画没播完（含还没放行的）
bool anim_busy(const DeckPage &p, const AnimTimeline &tl, float now_ms);
// 是否正有动画在演（不含"还没放行"，也不含收尾余量）
bool anim_playing(const DeckPage &p, const AnimTimeline &tl, float now_ms);
// 算出每个 patch 此刻的绘制状态
void anim_states(const DeckPage &p, const AnimTimeline &tl, float now_ms, std::vector<PatchState> &out);

// 把一页按动画状态合成成一张整页图（1280x720 原尺寸）。
// states 为空或元素个数不符 = 按原图直接输出。
bool compose_page(const DeckPage &p, const std::vector<PatchState> &states, Image &out);

}  // namespace hht
