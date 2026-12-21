// obs_hht_source.cpp —— OBS 插件：把 .hht 白板文档当成原生输入源
//
// 在 OBS 里表现为「HHT 白板文档」源类型，支持两种呈现方式：
//   ① 静态页   —— 整页一次性渲染（可翻页）
//   ② 逐笔回放 —— 底图缓存 + 笔迹层每帧重绘 + 镜头推拉，按视频时间轴播放
//
// 依赖：libobs（OBS Studio 开发头）+ zlib + 可选 freetype
#include <obs-module.h>
#include <graphics/graphics.h>
#include <util/platform.h>
#include <condition_variable>
#include <mutex>
#include <thread>

#ifdef HHT_HAVE_GTK
#include <gdk/gdkx.h>
#include <gtk/gtk.h>
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "hht_core.hpp"
#include "deck.hpp"
#include "media_player.hpp"

#define SRC_ID "hht_whiteboard_source"
#define SRC_NAME "HHT 白板文档"

enum { PLAY_STATIC = 0, PLAY_ANIMATE = 1 };

// 源支持两类课件：
//   · .hht        —— 白板文档（笔迹 + 运镜），核心库自己解析
//   · xxx.deck    —— 幻灯片型课件（PPT / 希沃白板），由 tools/make_deck.py 预先转帧
enum { KIND_NONE = 0, KIND_HHT = 1, KIND_DECK = 2 };


struct hht_source {
    obs_source_t *source = nullptr;
    std::shared_ptr<hht::Doc> doc;
    std::string path;
    std::string font;
    std::string err;

    std::atomic<int> mode{0};         // 0 auto, 1 view, 2 fit
    std::atomic<int> page{0};         // 0-based
    std::atomic<int> playback{PLAY_STATIC};
    std::atomic<int> speed_pct{100};  // 100 = 1x
    std::atomic<bool> loop{true};
    std::atomic<bool> playing{true};

    hht::Timeline timeline;
    std::shared_ptr<hht::Deck> deck;
    std::atomic<int> kind{KIND_NONE};
    std::atomic<float> elapsed_ms{0.f};

    // 图形资源（只在 graphics 上下文访问）
    std::vector<gs_texture_t *> tex;    // 静态模式：整页纹理
    const hht::Doc *tex_stamp = nullptr;
    uint32_t tex_w = 0, tex_h = 0;

    std::vector<gs_texture_t *> flat;   // 回放模式：每页底图（页内坐标 1:1）
    const hht::Doc *flat_stamp = nullptr;
    uint32_t flat_w = 0, flat_h = 0;

    gs_texture_t *ink = nullptr;        // 回放模式：笔迹层
    uint32_t ink_w = 0, ink_h = 0;
    float ink_at = -1.f;

    gs_texture_t *deck_tex[2] = {nullptr, nullptr};  // 幻灯片：当前页 + 下一页
    int deck_pg[2] = {-1, -1};

    // ── 页内音视频（.enbx 内嵌媒体） ──
    std::unique_ptr<hht::FfVideoPlayer> vplayer;
    std::unique_ptr<hht::FfAudioPlayer> aplayer;
    int media_pg = -1;           // 当前正在播媒体的页号，-1 表示没在播
    int log_pg = -1;             // 上次日志记录的渲染页
    std::mutex media_mx;         // 保护 vplayer/aplayer（GUI 线程 reload、tick、render 三处会碰）
    std::atomic<int> req_page{-1};      // 交互请求跳页（只有 tick 线程消费）
    bool media_paused_applied = false;  // tick 线程私有：暂停状态是否已同步给解码进程
    bool media_has_video = false;
    gs_texture_t *media_tex = nullptr;
    int media_w = 0, media_h = 0;
    std::atomic<bool> paused{false};     // 放映暂停（交互窗口里空格/双击）
    std::atomic<bool> bar_on{false};     // 交互窗口是否在前台（控制条只在此时画）
    std::atomic<bool> media_auto{true};
    std::atomic<bool> media_hold{true};  // 页面是否等媒体播完再翻
    std::atomic<int> media_vol{100};     // 媒体音量 %


    // 谁在渲染：OBS 的场景渲染跑图形线程，交互窗口的预览跑 UI 线程。
    // 记下第一次（必然是图形线程）的 id，之后 id 不同 = 这次是交互窗口在画，
    // 于是控制条只会出现在交互窗口里，绝不进录制/推流像素。

    // ── 媒体控制条（仅交互窗口可见的 UI，不进画面） ──
    std::atomic<float> req_off_ms{-1.f};  // 定位后要 seek 到的页内偏移，配合 req_page

    // ── 页切换过渡（交叉淡化 / 推入 / 溶解） ──
    gs_texture_t *trans_tex = nullptr;
    int trans_to = -1;
    int trans_kind = 0;
    int last_pg = -1;
    uint64_t trans_t0 = 0;

    // ── 页内对象动画（.enbx 的 Animations / AnimationOrders） ──
    // 事件线程放行、渲染线程求值，所以用锁保护时间轴
    hht::AnimTimeline anim_tl;
    int anim_pg = -1;          // 时间轴对应的页；-1 = 需要重置
    bool anim_settled = false; // 动画已播完，合成结果可以一直复用
    std::mutex anim_mx;
    gs_texture_t *anim_tex = nullptr;  // 每帧合成的整页图（动画期间）
    int anim_w = 0, anim_h = 0;
};

// ───────────────────────── 生命周期 ─────────────────────────

static const char *hht_get_name(void *) { return SRC_NAME; }

static void hht_update(void *data, obs_data_t *settings);
static void ctrl_bar_teardown(hht_source *s);
static float deck_page_start_ms(const hht::Deck &d, int page);

// "等媒体播完再翻页"开关：开=页时长取媒体长度，关=固定 5 s（媒体到点截断）
static void apply_media_hold(hht_source *s) {
    if (!s->deck) return;
    const bool hold = s->media_hold.load();
    for (auto &pg : s->deck->pages) {
        if (!pg.media.any()) continue;
        if (!hold) {
            pg.ms = 5000.f;
            continue;
        }
        float d = pg.media.has_video ? pg.media.video_ms : pg.media.audio_ms;
        float need = d > 0 ? d + 300.f : 5000.f;
        if (need < 5000.f) need = 5000.f;
        if (need > 300000.f) need = 300000.f;
        pg.ms = need;
    }
}

static void release_all(hht_source *s) {
    for (auto t : s->tex) if (t) gs_texture_destroy(t);
    s->tex.clear();
    s->tex_stamp = nullptr;
    s->tex_w = s->tex_h = 0;
    for (auto t : s->flat) if (t) gs_texture_destroy(t);
    s->flat.clear();
    s->flat_stamp = nullptr;
    s->flat_w = s->flat_h = 0;
    if (s->ink) gs_texture_destroy(s->ink);
    s->ink = nullptr;
    s->ink_w = s->ink_h = 0;
    s->ink_at = -1.f;
    for (int i = 0; i < 2; i++) {
        if (s->deck_tex[i]) gs_texture_destroy(s->deck_tex[i]);
        s->deck_tex[i] = nullptr;
        s->deck_pg[i] = -1;
    }
    if (s->media_tex) gs_texture_destroy(s->media_tex);
    s->media_tex = nullptr;
    s->media_w = s->media_h = 0;
    if (s->trans_tex) gs_texture_destroy(s->trans_tex);
    s->trans_tex = nullptr;
    s->trans_to = -1;
    s->trans_kind = 0;
    s->last_pg = -1;
    if (s->anim_tex) gs_texture_destroy(s->anim_tex);
    s->anim_tex = nullptr;
    s->anim_w = s->anim_h = 0;
    s->anim_pg = -1;
    s->anim_settled = false;
}

// ───────────────────────── 页内媒体控制 ─────────────────────────
// 只停播放器与状态，纹理销毁统一走 graphics 上下文（render/destroy）
static void stop_media(hht_source *s) {
    std::lock_guard<std::mutex> lk(s->media_mx);
    if (s->vplayer) { s->vplayer->close(); s->vplayer.reset(); }
    if (s->aplayer) { s->aplayer->close(); s->aplayer.reset(); }
    s->media_pg = -1;
    s->media_has_video = false;
}

// 渲染侧取帧：与 stop/start 互斥，避免换页瞬间拿到半销毁的播放器
static bool media_fetch_frame(hht_source *s, hht::VideoFrame &f) {
    std::lock_guard<std::mutex> lk(s->media_mx);
    if (!s->vplayer) return false;
    return s->vplayer->fetch(f);
}

static void media_set_paused(hht_source *s, bool p) {
    std::lock_guard<std::mutex> lk(s->media_mx);
    if (s->vplayer) s->vplayer->set_paused(p);
    if (s->aplayer) s->aplayer->set_paused(p);
}

static void start_media(hht_source *s, int page, float off_ms = 0.f) {
    if (!s->deck) return;
    std::lock_guard<std::mutex> lk(s->media_mx);
    if (page < 0 || page >= (int)s->deck->pages.size()) return;
    const hht::DeckMedia &m = s->deck->pages[page].media;
    if (!m.any()) return;
    if (!s->media_auto.load()) {
        blog(LOG_INFO, "[hht] 第 %d 页有内嵌媒体，但自动播放已关闭", page + 1);
        return;
    }
    s->media_pg = page;

    if (m.has_video && m.vw >= 16 && m.vh >= 16 && m.vw <= 4096 && m.vh <= 4096) {
        s->vplayer.reset(new hht::FfVideoPlayer(os_gettime_ns));
        double maxsec = m.video_ms > 0 ? m.video_ms / 1000.0 : -1.0;
        if (!s->vplayer->open(m.video_file, (m.clip_ms + off_ms) / 1000.0, maxsec, (int)m.vw,
                              (int)m.vh, 30)) {
            blog(LOG_WARNING, "[hht] 视频打开失败（第 %d 页）: %s", page + 1,
                 s->vplayer->last_error().c_str());
            s->vplayer.reset();
        } else {
            s->media_has_video = true;
        }
    }

    if (m.has_audio) {
        const float vbase = m.volume;
        obs_source_t *src = s->source;
        double maxsec = m.audio_ms > 0 ? m.audio_ms / 1000.0 : -1.0;
        s->aplayer.reset(new hht::FfAudioPlayer(os_gettime_ns));
        bool ok = s->aplayer->open(
            m.audio_file, (m.a_clip_ms + off_ms) / 1000.0, maxsec,
            [src, s, vbase](const float *in, int nframes, int ch, uint64_t ts) {
                // 音量在推送前统一乘掉，避免改动 OBS 混音链路；
                // 每块现读 media_vol，控制条上点静音能立刻生效
                const float gain = (float)s->media_vol.load() / 100.f * vbase;
                static thread_local std::vector<float> buf;
                buf.assign(in, in + (size_t)nframes * (size_t)ch);
                if (gain < 0.999f)
                    for (auto &v : buf) v *= gain;
                struct obs_source_audio a = {};
                a.data[0] = (const uint8_t *)buf.data();
                a.frames = (uint32_t)nframes;
                a.speakers = (ch == 2) ? SPEAKERS_STEREO : SPEAKERS_MONO;
                a.format = AUDIO_FORMAT_FLOAT;
                a.samples_per_sec = 48000;
                a.timestamp = ts;
                obs_source_output_audio(src, &a);
            });
        if (!ok) {
            blog(LOG_WARNING, "[hht] 音频打开失败（第 %d 页）: %s", page + 1,
                 s->aplayer->last_error().c_str());
            s->aplayer.reset();
        }
    }

    // 课件里没勾"自动播放"的素材：起播即暂停，等用户点播放键（进度条停在 0:00）
    if (!m.autoplay && off_ms <= 0.f) {
        s->paused = true;
        s->media_paused_applied = false;  // 交给 tick 线程去 SIGSTOP 播放器
        blog(LOG_INFO, "[hht] 第 %d 页素材未勾自动播放 → 停在 0:00，等手动播放", page + 1);
    }

    blog(LOG_INFO, "[hht] 第 %d 页媒体起播：视频=%d 音频=%d 时长=%.1fs 起点=+%.0fms", page + 1,
         (int)s->media_has_video, (int)(s->aplayer != nullptr),
         (double)(m.has_video ? m.video_ms : m.audio_ms) / 1000.0, (double)off_ms);
}

static void hht_reload(hht_source *s) {
    stop_media(s);
    s->timeline = hht::Timeline();
    s->deck.reset();
    s->kind = KIND_NONE;
    s->elapsed_ms = 0.f;
    s->ink_at = -1.f;
    for (int i = 0; i < 2; i++) s->deck_pg[i] = -1;
    if (s->path.empty()) {
        s->doc.reset();
        s->err = "未指定课件";
        return;
    }

    // ① 幻灯片型：xxx.deck 目录
    if (hht::is_deck_dir(s->path.c_str())) {
        auto dk = std::make_shared<hht::Deck>();
        std::string e;
        if (hht::load_deck(s->path.c_str(), *dk, e)) {
            s->deck = dk;
            s->doc.reset();
            s->kind = KIND_DECK;
            s->err.clear();
            blog(LOG_INFO, "[hht] 已载入幻灯片 %s：%d 页，%.1f 秒", dk->title.c_str(),
                 (int)dk->pages.size(), dk->duration() / 1000.0);
        } else {
            s->err = "幻灯片读取失败: " + e;
        }
        return;
    }

    // ② 希沃白板课件：.enbx（明文 ZIP，自带整页图）
    if (hht::is_enbx(s->path.c_str())) {
        auto dk = std::make_shared<hht::Deck>();
        std::string e;
        if (hht::load_enbx(s->path.c_str(), *dk, e)) {
            s->deck = dk;
            s->doc.reset();
            s->kind = KIND_DECK;
            s->err.clear();
            blog(LOG_INFO, "[hht] 已载入希沃课件 %s：%d 页，%.1f 秒", dk->title.c_str(),
                 (int)dk->pages.size(), dk->duration() / 1000.0);
        } else {
            s->err = "希沃课件读取失败: " + e;
        }
        return;
    }

    auto doc = std::make_shared<hht::Doc>();
    std::string err;
    if (hht::load(s->path.c_str(), nullptr, *doc, err)) {
        s->doc = doc;
        s->kind = KIND_HHT;
        s->err.clear();
        int p = s->page.load();
        if (p >= (int)doc->pages.size()) s->page = 0;
        s->timeline = hht::build_timeline(*doc);
        blog(LOG_INFO, "[hht] 已载入 %s：%d 页，回放时间轴 %.0f ms",
             s->path.c_str(), (int)doc->pages.size(), s->timeline.duration);
    } else {
        s->doc.reset();
        s->err = err;
    }
}

static void *hht_create(obs_data_t *settings, obs_source_t *source) {
    auto *s = new hht_source();
    s->source = source;
    hht_update(s, settings);
    return s;
}

static void hht_destroy(void *data) {
    auto *s = (hht_source *)data;
    ctrl_bar_teardown(s);
    stop_media(s);  // 先把解码线程停掉，再释放纹理与对象
    obs_enter_graphics();
    release_all(s);
    obs_leave_graphics();
    delete s;
}

static void hht_update(void *data, obs_data_t *settings) {
    auto *s = (hht_source *)data;
    const char *p = obs_data_get_string(settings, "path");
    const char *f = obs_data_get_string(settings, "font");
    bool needReload = s->path != (p ? p : "");
    s->path = p ? p : "";
    s->font = f ? f : "";
    s->mode = (int)obs_data_get_int(settings, "mode");
    s->page = (int)obs_data_get_int(settings, "page") - 1;
    if (s->page < 0) s->page = 0;
    s->playback = (int)obs_data_get_int(settings, "playback");
    int sp = (int)obs_data_get_int(settings, "speed");
    s->speed_pct = sp < 10 ? 10 : sp;
    s->loop = obs_data_get_bool(settings, "loop");
    s->media_auto = obs_data_get_bool(settings, "media_auto");
    s->media_hold = obs_data_get_bool(settings, "media_hold");
    int mv = (int)obs_data_get_int(settings, "media_vol");
    s->media_vol = mv < 0 ? 0 : (mv > 200 ? 200 : mv);
    if (needReload || (!s->doc && !s->deck)) hht_reload(s);
    else apply_media_hold(s);
}

static uint32_t hht_width(void *data) {
    auto *s = (hht_source *)data;
    if (s->deck) return (uint32_t)s->deck->w;
    return s->doc ? (uint32_t)s->doc->screenW : 1920;
}
static uint32_t hht_height(void *data) {
    auto *s = (hht_source *)data;
    if (s->deck) return (uint32_t)s->deck->h;
    return s->doc ? (uint32_t)s->doc->screenH : 1080;
}

// 工具条默认隐藏，只有点到页内音视频元件才露出来
static std::atomic<bool> g_show_bar{false};

// ───────────────────────── 时间推进 ─────────────────────────

static void hht_video_tick(void *data, float seconds) {
    auto *s = (hht_source *)data;

    // 页内媒体：所有播放器操作都只在这个线程做（与 render 同线程），事件线程只写原子量
    if (s->kind.load() == KIND_DECK && s->deck) {
        int req = s->req_page.exchange(-1);
        if (req >= 0) {
            float off = s->req_off_ms.exchange(-1.f);
            stop_media(s);
            start_media(s, req, off > 0.f ? off : 0.f);
        } else {
            int cur = (s->playback.load() == PLAY_ANIMATE) ? s->deck->page_at(s->elapsed_ms.load())
                                                           : s->page.load();
            if (cur != s->media_pg) {
                stop_media(s);
                start_media(s, cur);
            }
        }
        bool p = s->paused.load();
        if (p != s->media_paused_applied) {
            s->media_paused_applied = p;
            media_set_paused(s, p);
        }
    }

    if (s->playback.load() != PLAY_ANIMATE) {
        // 静态页：本页有媒体在播时也要推进时间轴，否则控制条进度条永远停在 0:00
        if (!s->deck || s->paused.load()) return;
        const int pg = s->page.load();
        if (pg < 0 || pg >= (int)s->deck->pages.size()) return;
        const hht::DeckPage &dp = s->deck->pages[pg];
        const float len = dp.media.has_video ? dp.media.video_ms
                                             : (dp.media.has_audio ? dp.media.audio_ms : 0.f);
        // 没有媒体也没有动画的普通页：静态模式不推进时间轴
        if (len <= 0.f && !dp.animated()) return;
        const float st = deck_page_start_ms(*s->deck, pg);
        float t = s->elapsed_ms.load();
        if (t < st) t = st;
        t += seconds * 1000.f;
        // 有媒体：到媒体结尾就停；纯动画页：时间跟着点击一直走，
        // 否则动画起点会被"页时长"卡死，演到一半就不动了
        if (len > 0.f) {
            if (t > st + len) t = st + len;
        }
        s->elapsed_ms = t;
        return;
    }

    double dur = 0.0;
    if (s->kind.load() == KIND_DECK && s->deck) dur = s->deck->duration();
    else if (s->kind.load() == KIND_HHT && s->doc) dur = s->timeline.duration;
    if (dur <= 0.0) return;

    if (s->paused.load()) return;  // 交互暂停：时间轴不动，媒体已 SIGSTOP

    float sp = (float)s->speed_pct.load() / 100.f;
    float t = s->elapsed_ms.load() + seconds * 1000.f * sp;
    if (t >= (float)dur) t = s->loop.load() ? 0.f : (float)dur;
    if (t < 0.f) t = 0.f;
    s->elapsed_ms = t;
}

// ───────────────────────── 渲染 ─────────────────────────

static void ensure_overview_textures(hht_source *s) {
    if (!s->doc) return;
    const int n = (int)s->doc->pages.size();
    const uint32_t w = (uint32_t)s->doc->screenW, h = (uint32_t)s->doc->screenH;
    if (s->tex_stamp == s->doc.get() && s->tex.size() == (size_t)n &&
        s->tex_w == w && s->tex_h == h)
        return;

    for (auto t : s->tex) if (t) gs_texture_destroy(t);
    s->tex.assign(n, nullptr);
    s->tex_w = w;
    s->tex_h = h;

    std::string fontPath = s->font.empty() ? hht::find_cjk_font() : s->font;
    for (int i = 0; i < n; i++) {
        hht::Image im;
        std::string err;
        if (!hht::render_page(*s->doc, i, (int)w, (int)h, s->mode.load(), fontPath.c_str(), im, err)) {
            blog(LOG_WARNING, "[hht] 第 %d 页渲染失败: %s", i + 1, err.c_str());
            continue;
        }
        const uint8_t *ptr = im.rgba.data();
        s->tex[i] = gs_texture_create(im.w, im.h, GS_RGBA, 1, &ptr, 0);
    }
    s->tex_stamp = s->doc.get();
}

// 底图：按页内坐标 1:1 渲染一次并缓存，之后只做矩阵变换
static gs_texture_t *flat_texture(hht_source *s, int page) {
    if (!s->doc || page < 0 || page >= (int)s->doc->pages.size()) return nullptr;
    const uint32_t w = (uint32_t)s->doc->screenW, h = (uint32_t)s->doc->screenH;
    if (s->flat_stamp != s->doc.get() || s->flat.size() != s->doc->pages.size() ||
        s->flat_w != w || s->flat_h != h) {
        for (auto t : s->flat) if (t) gs_texture_destroy(t);
        s->flat.assign(s->doc->pages.size(), nullptr);
        s->flat_stamp = s->doc.get();
        s->flat_w = w;
        s->flat_h = h;
    }
    if (!s->flat[page]) {
        std::string fontPath = s->font.empty() ? hht::find_cjk_font() : s->font;
        hht::Image im;
        std::string err;
        if (hht::render_page_flat(*s->doc, page, (int)w, (int)h, fontPath.c_str(), im, err)) {
            const uint8_t *ptr = im.rgba.data();
            s->flat[page] = gs_texture_create(im.w, im.h, GS_RGBA, 1, &ptr, 0);
        } else {
            blog(LOG_WARNING, "[hht] 底图渲染失败(第 %d 页): %s", page + 1, err.c_str());
        }
    }
    return s->flat[page];
}

// 笔迹层：时间明显变化才重绘（限到约 25fps，避免每帧都跑一遍笔迹合成）
static gs_texture_t *ink_texture(hht_source *s, float t) {
    if (!s->doc || s->timeline.spans.empty()) return nullptr;
    const uint32_t w = (uint32_t)s->doc->screenW, h = (uint32_t)s->doc->screenH;
    bool need = (s->ink_at < 0.f) || (t - s->ink_at > 40.f) || (t < s->ink_at) ||
                s->ink_w != w || s->ink_h != h;
    if (!need && s->ink) return s->ink;

    hht::Image im;
    std::string err;
    if (!hht::render_ink(*s->doc, s->timeline, t, (int)w, (int)h, im, err)) {
        blog(LOG_WARNING, "[hht] 笔迹层渲染失败: %s", err.c_str());
        return s->ink;
    }
    if (s->ink) gs_texture_destroy(s->ink);
    const uint8_t *ptr = im.rgba.data();
    s->ink = gs_texture_create(im.w, im.h, GS_RGBA, 1, &ptr, 0);
    s->ink_w = w;
    s->ink_h = h;
    s->ink_at = t;
    return s->ink;
}

// 幻灯片：只缓存当前页与相邻页，避免 20 页全量图占显存
static gs_texture_t *deck_texture(hht_source *s, int page) {
    if (!s->deck || page < 0 || page >= (int)s->deck->pages.size()) return nullptr;
    for (int i = 0; i < 2; i++)
        if (s->deck_pg[i] == page && s->deck_tex[i]) return s->deck_tex[i];

    int slot = (s->deck_tex[0] == nullptr) ? 0 : (s->deck_tex[1] == nullptr ? 1 : -1);
    if (slot < 0) {
        // 两格都占着：覆盖掉离当前页更远的那个
        int d0 = std::abs(s->deck_pg[0] - page);
        int d1 = std::abs(s->deck_pg[1] - page);
        slot = (d0 >= d1) ? 0 : 1;
        if (s->deck_tex[slot]) gs_texture_destroy(s->deck_tex[slot]);
        s->deck_tex[slot] = nullptr;
    }

    const hht::Image &src = s->deck->pages[page].img;
    if (!src.ok()) return nullptr;
    const uint8_t *ptr = src.rgba.data();
    gs_texture_t *t = gs_texture_create(src.w, src.h, GS_RGBA, 1, &ptr, 0);
    s->deck_tex[slot] = t;
    s->deck_pg[slot] = page;
    return t;
}


// 页内动画取纹理：有动画的页每帧按时间轴合成一张整页图再上传；
// 动画播完就停在最后一次合成结果上，不再重算。
static gs_texture_t *deck_frame_texture(hht_source *s, int pg) {
    if (!s->deck || pg < 0 || pg >= (int)s->deck->pages.size()) return nullptr;
    const hht::DeckPage &p = s->deck->pages[pg];
    if (!p.animated()) { s->anim_settled = false; return deck_texture(s, pg); }

    const float st0 = deck_page_start_ms(*s->deck, pg);
    float now = s->elapsed_ms.load() - st0;
    if (now < 0.f) now = 0.f;

    std::vector<hht::PatchState> states;
    bool settled = false;
    {
        std::lock_guard<std::mutex> lk(s->anim_mx);
        if (s->anim_pg != pg) {
            hht::anim_reset(p, s->anim_tl);
            s->anim_pg = pg;
            s->anim_settled = false;
            int clicks = 0;
            for (auto &pt : p.patches) {
                bool c = false;
                for (auto &k : pt.keys) if (k.trigger == 0) c = true;
                if (c) clicks++;
            }
            blog(LOG_INFO, "[hht] 第 %d 页动画启动：%d 个动画元素，%d 个单击步", pg + 1,
                 (int)p.patches.size(), clicks);
        }
        settled = (s->anim_tl.released >= (int)p.patches.size()) && !hht::anim_busy(p, s->anim_tl, now);
        if (settled && s->anim_settled && s->anim_tex) return s->anim_tex;
        hht::anim_states(p, s->anim_tl, now, states);
    }

    hht::Image im;
    if (!hht::compose_page(p, states, im)) return deck_texture(s, pg);
    if (!s->anim_tex || s->anim_w != im.w || s->anim_h != im.h) {
        if (s->anim_tex) gs_texture_destroy(s->anim_tex);
        s->anim_tex = gs_texture_create(im.w, im.h, GS_RGBA, 1, nullptr, GS_DYNAMIC);
        s->anim_w = im.w;
        s->anim_h = im.h;
    }
    if (!s->anim_tex) return deck_texture(s, pg);
    gs_texture_set_image(s->anim_tex, im.rgba.data(), (uint32_t)im.w * 4, false);
    if (settled) s->anim_settled = true;
    return s->anim_tex;
}

static void draw_with_view(gs_texture_t *t, uint32_t tw, uint32_t th,
                           const hht::FrameView &fv, float screenW) {
    if (!t) return;
    const float S = fv.s;
    gs_matrix_push();
    gs_matrix_translate3f(screenW * 0.5f - S * fv.ox, 700.f - S * fv.oy, 0.f);
    gs_matrix_scale3f(S, S, 1.f);
    gs_draw_sprite(t, 0, tw, th);
    gs_matrix_pop();
}

static void hht_video_render(void *data, gs_effect_t *) {
    auto *s = (hht_source *)data;
    if (!s->doc && !s->deck) return;


    obs_enter_graphics();
    if (s->kind.load() == KIND_DECK && s->deck) {
        const bool anim = (s->playback.load() == PLAY_ANIMATE);
        int pg = anim ? s->deck->page_at(s->elapsed_ms.load()) : s->page.load();
        if (pg != s->log_pg) {
            s->log_pg = pg;
            blog(LOG_INFO, "[hht] 渲染页 → %d（t=%.0fms, anim=%d）", pg + 1,
                 (double)s->elapsed_ms.load(), (int)anim);
        }
        gs_effect_t *e2 = obs_get_base_effect(OBS_EFFECT_DEFAULT);
        gs_eparam_t *im2 = gs_effect_get_param_by_name(e2, "image");

        const int W = s->deck->w, H = s->deck->h;
        gs_texture_t *t = deck_frame_texture(s, pg);

        // 页切换过渡：整页图另存一份独立纹理，按课件的 TransitionKey 演
        // （Fade 交叉淡化 / SlideToLeft 等推入 / Dissolve 随机格溶解）
        bool trans_on = false;
        float tpr = 1.f;
        int tkind = hht::TRANS_NONE;
        if (pg != s->last_pg) {
            if (s->last_pg >= 0 && s->last_pg < (int)s->deck->pages.size()) {
                const hht::Image &old = s->deck->pages[s->last_pg].img;
                if (old.ok()) {
                    if (s->trans_tex) gs_texture_destroy(s->trans_tex);
                    const uint8_t *op = old.rgba.data();
                    s->trans_tex = gs_texture_create(old.w, old.h, GS_RGBA, 1, &op, 0);
                    s->trans_to = pg;
                    s->trans_t0 = os_gettime_ns();
                    s->trans_kind = s->deck->pages[pg].trans;
                    if (s->trans_kind != hht::TRANS_NONE)
                        blog(LOG_INFO, "[hht] 转场：第 %d 页 → 第 %d 页 kind=%d", s->last_pg + 1, pg + 1,
                             s->trans_kind);
                }
            }
            s->last_pg = pg;
        }
        if (s->trans_tex && s->trans_to == pg) {
            const float age_ms = (float)((os_gettime_ns() - s->trans_t0) / 1000000ULL);
            const float dur = 420.f;
            if (age_ms >= dur || s->trans_kind == hht::TRANS_NONE || s->trans_kind == hht::TRANS_OTHER) {
                gs_texture_destroy(s->trans_tex);
                s->trans_tex = nullptr;
                s->trans_to = -1;
            } else {
                trans_on = true;
                tpr = age_ms / dur;
                tkind = s->trans_kind;
            }
        }

        auto draw_at = [&](gs_texture_t *tx, float dx, float dy) {
            if (!tx) return;
            gs_matrix_push();
            gs_matrix_translate3f(dx, dy, 0.f);
            gs_effect_set_texture(im2, tx);
            while (gs_effect_loop(e2, "Draw")) gs_draw_sprite(tx, 0, (uint32_t)W, (uint32_t)H);
            gs_matrix_pop();
        };

        if (trans_on && tkind >= hht::TRANS_SLIDE_LEFT && tkind <= hht::TRANS_SLIDE_DOWN) {
            // 旧页被推走，新页从另一侧推进来
            float dx = 0.f, dy = 0.f;
            if (tkind == hht::TRANS_SLIDE_LEFT) dx = (float)W * tpr;
            else if (tkind == hht::TRANS_SLIDE_RIGHT) dx = -(float)W * tpr;
            else if (tkind == hht::TRANS_SLIDE_UP) dy = (float)H * tpr;
            else dy = -(float)H * tpr;
            float ox = dx, oy = dy;
            if (tkind == hht::TRANS_SLIDE_LEFT) ox -= (float)W;
            else if (tkind == hht::TRANS_SLIDE_RIGHT) ox += (float)W;
            else if (tkind == hht::TRANS_SLIDE_UP) oy -= (float)H;
            else oy += (float)H;
            draw_at(s->trans_tex, ox, oy);
            draw_at(t, dx, dy);
        } else if (trans_on && tkind == hht::TRANS_DISSOLVE) {
            // 新页在下，旧页按 16x9 网格随机消失
            draw_at(t, 0.f, 0.f);
            const int cols = 16, rows = 9;
            const float cw = (float)W / cols, ch = (float)H / rows;
            const uint32_t tw2 = (uint32_t)s->deck->pages[s->last_pg].img.w;
            const uint32_t th2 = (uint32_t)s->deck->pages[s->last_pg].img.h;
            for (int cy = 0; cy < rows; cy++) {
                for (int cx = 0; cx < cols; cx++) {
                    unsigned hsh = (unsigned)(cy * cols + cx) * 2654435761u;
                    hsh ^= hsh >> 13;
                    hsh *= 0x27d4eb2du;
                    hsh ^= hsh >> 15;
                    const float rk = (float)(hsh % 10007u) / 10007.f;
                    if (rk <= tpr) continue;  // 这一格已经溶掉
                    gs_matrix_push();
                    gs_matrix_translate3f(cw * cx, ch * cy, 0.f);
                    gs_effect_set_texture(im2, s->trans_tex);
                    while (gs_effect_loop(e2, "Draw"))
                        gs_draw_sprite_subregion(s->trans_tex, 0, (uint32_t)(tw2 * cx / cols),
                                                 (uint32_t)(th2 * cy / rows), (uint32_t)(tw2 / cols),
                                                 (uint32_t)(th2 / rows));
                    gs_matrix_pop();
                }
            }
        } else {
            draw_at(t, 0.f, 0.f);
            if (trans_on) {  // Fade：旧页盖在上面逐渐透明
                gs_eparam_t *col2 = gs_effect_get_param_by_name(e2, "color");
                if (col2) {
                    struct vec4 ca;
                    vec4_set(&ca, 1.f, 1.f, 1.f, 1.f - tpr);
                    gs_effect_set_vec4(col2, &ca);
                    gs_effect_set_texture(im2, s->trans_tex);
                    while (gs_effect_loop(e2, "Draw")) gs_draw_sprite(s->trans_tex, 0, (uint32_t)W, (uint32_t)H);
                    vec4_set(&ca, 1.f, 1.f, 1.f, 1.f);
                    gs_effect_set_vec4(col2, &ca);
                }
            }
        }

        // 页内视频：叠在整页图之上，按元素矩形定位（同一 1280x720 坐标系）
        if (pg >= 0 && pg < (int)s->deck->pages.size() && s->media_pg == pg &&
            s->deck->pages[pg].media.has_video && s->vplayer) {
            const hht::DeckMedia &m = s->deck->pages[pg].media;
            hht::VideoFrame f;
            if (media_fetch_frame(s, f)) {
                if (!s->media_tex || s->media_w != f.w || s->media_h != f.h) {
                    if (s->media_tex) gs_texture_destroy(s->media_tex);
                    s->media_tex = gs_texture_create(f.w, f.h, GS_RGBA, 1, nullptr, GS_DYNAMIC);
                    s->media_w = f.w;
                    s->media_h = f.h;
                }
                if (s->media_tex)
                    gs_texture_set_image(s->media_tex, f.rgba.data(), (uint32_t)f.w * 4, false);
            }
            if (s->media_tex) {
                gs_matrix_push();
                gs_matrix_translate3f(m.vx, m.vy, 0.f);
                gs_effect_set_texture(im2, s->media_tex);
                while (gs_effect_loop(e2, "Draw"))
                    gs_draw_sprite(s->media_tex, 0, (uint32_t)m.vw, (uint32_t)m.vh);
                gs_matrix_pop();
            }
        }
        obs_leave_graphics();
        return;
    }
    gs_effect_t *eff = obs_get_base_effect(OBS_EFFECT_DEFAULT);
    gs_eparam_t *img = gs_effect_get_param_by_name(eff, "image");

    if (s->playback.load() == PLAY_ANIMATE) {
        float t = s->elapsed_ms.load();
        hht::FrameView fv = hht::frame_view(*s->doc, s->timeline, t);
        gs_texture_t *base = flat_texture(s, fv.page);
        gs_texture_t *ink = ink_texture(s, t);
        const uint32_t w = (uint32_t)s->doc->screenW, h = (uint32_t)s->doc->screenH;

        gs_effect_set_texture(img, base);
        while (gs_effect_loop(eff, "Draw")) draw_with_view(base, w, h, fv, s->doc->screenW);

        gs_effect_set_texture(img, ink);
        while (gs_effect_loop(eff, "Draw")) draw_with_view(ink, w, h, fv, s->doc->screenW);
    } else {
        ensure_overview_textures(s);
        int p = s->page.load();
        if (p >= 0 && p < (int)s->tex.size() && s->tex[p]) {
            gs_texture_t *t = s->tex[p];
            gs_effect_set_texture(img, t);
            while (gs_effect_loop(eff, "Draw")) gs_draw_sprite(t, 0, s->tex_w, s->tex_h);
        }
    }
    obs_leave_graphics();
}

// ───────────────────── 交互控制（放映）与底部工具箱 ─────────────────────
// 通过源面板右键 →「交互」打开的窗口里操作。
// 事件坐标是 OBS 换算后的"源坐标"：0..deck.w / 0..deck.h。

// 注意必须返回 float：页时长是 float（媒体探测出来的 45702.x ms），
// 用 int 截断会让"第 5 页起点"落到第 4 页边界之前 51ms，翻页就会卡在同一页。
static float deck_page_start_ms(const hht::Deck &d, int page) {
    float t = 0.f;
    for (int i = 0; i < page && i < (int)d.pages.size(); i++) t += d.pages[i].ms;
    return t;
}

// 事件线程只写 paused 原子量，真正的 SIGSTOP/SIGCONT 由 tick 线程同步过去，
// 避免 GUI 线程与视频线程同时动同一个播放器
static void set_paused_all(hht_source *s, bool p) {
    s->paused = p;
    blog(LOG_INFO, "[hht] 交互：%s", p ? "暂停" : "继续");
}

static void goto_page(hht_source *s, int page, bool pause) {
    if (!s->deck || s->deck->pages.empty()) return;
    const int n = (int)s->deck->pages.size();
    if (page < 0) page = 0;
    if (page >= n) page = n - 1;
    const float st = deck_page_start_ms(*s->deck, page);
    s->elapsed_ms = st;
    s->page = page;
    s->req_off_ms = 0.f;
    s->req_page = page;  // 让 tick 线程按新页重建媒体
    g_show_bar = false;  // 换页了，工具条收起来
    {
        std::lock_guard<std::mutex> lk(s->anim_mx);
        s->anim_pg = -1;  // 换页：页内动画从头再演
        s->anim_settled = false;
    }
    if (pause) set_paused_all(s, true);
    blog(LOG_INFO, "[hht] 交互：第 %d/%d 页（t=%.0fms，页时长=%.0fms）", page + 1, n, (double)st,
         (double)s->deck->pages[page].ms);
}

// 拖进度条定位：落到"页 + 页内偏移"，媒体从该偏移重新起播
static void goto_time(hht_source *s, float ms, bool pause) {
    if (!s->deck || s->deck->pages.empty()) return;
    const int n = (int)s->deck->pages.size();
    const float dur = s->deck->duration();
    if (ms < 0.f) ms = 0.f;
    if (dur > 0.f && ms > dur) ms = dur;
    int pg = s->deck->page_at(ms);
    if (pg < 0) pg = 0;
    if (pg >= n) pg = n - 1;
    float st = deck_page_start_ms(*s->deck, pg);
    float off = ms - st;
    if (off < 0.f) off = 0.f;
    s->elapsed_ms = ms;
    s->page = pg;
    s->req_off_ms = off;
    s->req_page = pg;
    {
        std::lock_guard<std::mutex> lk(s->anim_mx);
        s->anim_pg = -1;
        s->anim_settled = false;
    }
    if (pause) set_paused_all(s, true);
    blog(LOG_INFO, "[hht] 交互：定位 %d:%02d（第 %d/%d 页，页内 +%.0fms）", (int)(ms / 60000.f),
         (int)((int)(ms / 1000.f) % 60), pg + 1, n, (double)off);
}

static int cur_page(hht_source *s) {
    if (!s->deck) return 0;
    if (s->playback.load() != PLAY_ANIMATE) return s->page.load();
    return s->deck->page_at(s->elapsed_ms.load());
}

// 点击推进页内动画：把手上下一个"单击时"动画放行。
// 返回 true = 这次点击被动画吃掉，不应该翻页。
static bool page_anim_click(hht_source *s) {
    if (!s->deck) return false;
    const int pg = cur_page(s);
    if (pg < 0 || pg >= (int)s->deck->pages.size()) return false;
    const hht::DeckPage &p = s->deck->pages[pg];
    if (!p.animated()) return false;
    const float st0 = deck_page_start_ms(*s->deck, pg);
    float now = s->elapsed_ms.load() - st0;
    if (now < 0.f) now = 0.f;
    std::lock_guard<std::mutex> lk(s->anim_mx);
    if (s->anim_pg != pg) {
        hht::anim_reset(p, s->anim_tl);
        s->anim_pg = pg;
    }
    if (s->anim_tl.released >= (int)p.patches.size()) {
        // 动画还在演：这次点击只当"跳过"，不翻页，免得手快点飞了页
        return hht::anim_playing(p, s->anim_tl, now);
    }
    hht::anim_advance(p, s->anim_tl, now);
    s->anim_settled = false;
    // 暂停中点动画没反应最要命：放行了就自动恢复播放
    if (s->paused.load()) set_paused_all(s, false);
    blog(LOG_INFO, "[hht] 动画推进：第 %d 页 第 %d/%d 步", pg + 1, s->anim_tl.released,
         (int)p.patches.size());
    return true;
}

static void toggle_pause(hht_source *s) {
    set_paused_all(s, !s->paused.load());  // 静态页也要能暂停（媒体 SIGSTOP + 时间轴停走）
}

// ── 交互事件：只管翻页/暂停/键盘。控制条不在画面里画（GTK 窗口负责） ──
static void ctrl_bar_attach(hht_source *s);  // 定义在文件后部（GTK）

// 点是不是落在当前页那个音视频元件上（1280x720 页坐标系）
static bool hit_page_media(hht_source *s, int x, int y) {
    if (!s->deck) return false;
    const int pg = cur_page(s);
    if (pg < 0 || pg >= (int)s->deck->pages.size()) return false;
    const hht::DeckMedia &m = s->deck->pages[pg].media;
    if (!m.has_video && !m.has_audio) return false;
    if (m.vw <= 0.f || m.vh <= 0.f) return false;
    return x >= m.vx - 4 && x <= m.vx + m.vw + 4 && y >= m.vy - 4 && y <= m.vy + m.vh + 4;
}

static void hht_mouse_click(void *data, const struct obs_mouse_event *event, int32_t type,
                            bool mouse_up, uint32_t click_count) {
    auto *s = (hht_source *)data;
    if (mouse_up || !event || !s->deck) return;

    const int w = s->deck->w;
    blog(LOG_INFO, "[hht] 点击 type=%d count=%u 坐标=(%d,%d) 源=%dx%d", (int)type, click_count,
         event->x, event->y, w, s->deck->h);

    if (click_count >= 2) {  // 双击 = 暂停/继续
        toggle_pause(s);
        return;
    }
    if (type != MOUSE_RIGHT && hit_page_media(s, event->x, event->y)) {
        // 点在页内音频/视频元件上：不翻页，保证它自己的控制条在位
        blog(LOG_INFO, "[hht] 点中页内媒体元件 (%d,%d)，不翻页，工具条显示", event->x, event->y);
        g_show_bar = true;
        ctrl_bar_attach(s);
        return;
    }

    if (type == MOUSE_RIGHT) {
        goto_page(s, cur_page(s) - 1, true);
        return;
    }
    if (type == MOUSE_LEFT) {
        // 左侧 1/3 上一页；其余先推进页内动画，动画放完了才翻页（和课件放映一致）
        if (event->x < w / 3) { goto_page(s, cur_page(s) - 1, true); return; }
        if (page_anim_click(s)) return;
        goto_page(s, cur_page(s) + 1, true);
    }
}

static void hht_mouse_wheel(void *data, const struct obs_mouse_event *, int, int y_delta) {
    auto *s = (hht_source *)data;
    if (!s->deck) return;
    if (y_delta > 0) goto_page(s, cur_page(s) - 1, true);
    else if (y_delta < 0) {
        if (page_anim_click(s)) return;
        goto_page(s, cur_page(s) + 1, true);
    }
}

static void hht_mouse_move(void *, const struct obs_mouse_event *, bool) {}

static void hht_focus(void *data, bool focus) {
    auto *s = (hht_source *)data;
    s->bar_on = focus;
    if (focus) ctrl_bar_attach(s);  // 交互窗口出现 → 把真正的 UI 控制条贴到它底部
    blog(LOG_INFO, "[hht] 交互窗口 %s", focus ? "获得焦点（控制条就位）" : "失去焦点");
}

static void hht_key_click(void *data, const struct obs_key_event *event, bool key_up) {
    auto *s = (hht_source *)data;
    if (key_up || !event || !s->deck) return;
    const uint32_t vk = event->native_vkey;  // Linux 下是 X11 keysym
    if (event->text && event->text[0] == ' ') {
        toggle_pause(s);
        return;
    }
    switch (vk) {
    case 0xFF53:  // Right
    case 0xFF56:  // Next(PageDown)
    case 'n':
    case 'N':
        if (page_anim_click(s)) return;  // 页内动画先走完
        goto_page(s, cur_page(s) + 1, true);
        break;
    case 0xFF51:  // Left
    case 0xFF55:  // Prior(PageUp)
    case 'p':
    case 'P':
        goto_page(s, cur_page(s) - 1, true);
        break;
    case 0xFF50:  // Home
        goto_page(s, 0, true);
        break;
    case 0xFF57:  // End
        goto_page(s, (int)s->deck->pages.size() - 1, true);
        break;
    case 0xFF0D:  // Return
    case 0xFF8D:
        if (page_anim_click(s)) return;
        goto_page(s, cur_page(s) + 1, true);
        break;
    default:
        break;
    }
}

// 音频走 obs_source_output_audio 推送，这里只是声明"本源自带音频、无需从混音取"
static bool hht_audio_render(void *, uint64_t *, struct obs_source_audio_mix *, uint32_t, size_t,
                             size_t) {
    return false;
}

// ───────────────────────── 属性面板 ─────────────────────────

static bool on_reload_clicked(obs_properties_t *, obs_property_t *, void *data) {
    hht_reload((hht_source *)data);
    return true;
}

static bool on_rewind_clicked(obs_properties_t *, obs_property_t *, void *data) {
    auto *s = (hht_source *)data;
    s->elapsed_ms = 0.f;
    s->ink_at = -1.f;
    return true;
}

static obs_properties_t *hht_properties(void *data) {
    auto *s = (hht_source *)data;
    obs_properties_t *p = obs_properties_create();

    obs_properties_add_path(p, "path", "课件（.hht / .enbx / xxx.deck 目录）", OBS_PATH_FILE,
                            "HiteBoard 文档 (*.hht);;希沃白板课件 (*.enbx);;PPT 转帧目录 (manifest.json);;所有文件 (*)",
                            nullptr);

    obs_property_t *pb = obs_properties_add_list(p, "playback", "呈现方式",
                                                 OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
    obs_property_list_add_int(pb, "静态整页（翻页）", PLAY_STATIC);
    obs_property_list_add_int(pb, "逐笔回放（笔迹 + 运镜）", PLAY_ANIMATE);

    obs_properties_add_int(p, "speed", "回放速度 (%)", 10, 400, 10);
    obs_properties_add_bool(p, "loop", "循环播放");

    obs_property_t *mode = obs_properties_add_list(p, "mode", "构图模式（静态整页用）",
                                                   OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
    obs_property_list_add_int(mode, "自动", hht::MODE_AUTO);
    obs_property_list_add_int(mode, "作者视图", hht::MODE_VIEW);
    obs_property_list_add_int(mode, "自适应铺满", hht::MODE_FIT);

    obs_properties_add_int(p, "page", "页码", 1, 999, 1);

    obs_properties_add_bool(p, "media_auto", "播放课件内嵌音视频（.enbx 的 MP4/MP3）");
    obs_properties_add_bool(p, "media_hold", "等媒体播完再翻页（关掉则固定 5 秒/页）");
    obs_properties_add_int(p, "media_vol", "媒体音量 (%)", 0, 200, 5);
    obs_properties_add_text(p, "font", "中文字体路径（留空自动查找）", OBS_TEXT_DEFAULT);
    obs_properties_add_button(p, "reload", "重新加载", on_reload_clicked);
    obs_properties_add_button(p, "rewind", "回放回到开头", on_rewind_clicked);

    std::string info;
    if (!s) info = "（未初始化）";
    else if (!s->err.empty()) info = "错误：" + s->err;
    else if (s->kind == KIND_DECK && s->deck) {
        int nv = 0, na = 0;
        for (auto &pg : s->deck->pages) {
            if (pg.media.has_video) nv++;
            if (pg.media.has_audio) na++;
        }
        char buf[420];
        snprintf(buf, sizeof(buf),
                 "幻灯片：%d 页，%dx%d，总时长 %.1f 秒；内嵌媒体：%d 个视频页 / %d 个音频页",
                 (int)s->deck->pages.size(), s->deck->w, s->deck->h,
                 s->deck->duration() / 1000.0, nv, na);
        info = buf;
    } else if (s->doc) {
        char buf[320];
        snprintf(buf, sizeof(buf), "白板：%d 页，屏幕 %.0fx%.0f，笔迹 %d 笔，回放时长 %.1f 秒",
                 (int)s->doc->pages.size(), s->doc->screenW, s->doc->screenH,
                 (int)s->timeline.spans.size(), s->timeline.duration / 1000.0);
        info = buf;
    } else info = "尚未加载课件";
    obs_properties_add_text(p, "info", info.c_str(), OBS_TEXT_INFO);

    return p;
}

static void hht_defaults(obs_data_t *settings) {
    obs_data_set_default_string(settings, "path", "");
    obs_data_set_default_string(settings, "font", "");
    obs_data_set_default_int(settings, "mode", hht::MODE_AUTO);
    obs_data_set_default_int(settings, "page", 1);
    obs_data_set_default_int(settings, "playback", PLAY_STATIC);
    obs_data_set_default_int(settings, "speed", 100);
    obs_data_set_default_bool(settings, "loop", true);
    obs_data_set_default_bool(settings, "media_auto", true);
    obs_data_set_default_bool(settings, "media_hold", true);
    obs_data_set_default_int(settings, "media_vol", 100);
}

// ───────────────────────── 模块注册 ─────────────────────────

// 另一个源类型：手机投屏（网络流），定义在 obs_net_source.cpp
void net_register_source(void);

OBS_DECLARE_MODULE()

bool obs_module_load(void) {
    obs_source_info info = {};
    info.id = SRC_ID;
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.icon_type = OBS_ICON_TYPE_SLIDESHOW;  // 课件源：用"幻灯片"这个内置图标
    // OBS_SOURCE_INTERACTION(1<<5) 决定源列表右键菜单里出不出现「交互」项，
    // 它跟 CUSTOM_DRAW(1<<3) 不是一个位，两个都要给。
    info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_AUDIO | OBS_SOURCE_CUSTOM_DRAW |
                        OBS_SOURCE_INTERACTION;
    info.get_name = hht_get_name;
    info.create = hht_create;
    info.destroy = hht_destroy;
    info.update = hht_update;
    info.get_defaults = hht_defaults;
    info.get_properties = hht_properties;
    info.get_width = hht_width;
    info.get_height = hht_height;
    info.video_tick = hht_video_tick;
    info.video_render = hht_video_render;
    info.audio_render = hht_audio_render;
    info.mouse_click = hht_mouse_click;
    info.mouse_move = hht_mouse_move;
    info.mouse_wheel = hht_mouse_wheel;
    info.focus = hht_focus;
    info.key_click = hht_key_click;
    obs_register_source(&info);
    blog(LOG_INFO, "[hht] HHT 白板文档源已注册（支持逐笔回放）");

    net_register_source();
    return true;
}

// ───────────────────── 媒体控制条（GTK 窗口 = 真 UI） ─────────────────────
// 关键点：obs_source_video_render 画出去的就是画面像素，一定进录制/推流。
// 所以控制条做成一个独立的 GTK 顶层窗口（无边框、置顶、不接受焦点），
// 交互窗口一打开就贴在它底部居中。窗口内容全部用 cairo 自绘（不碰 CSS 引擎）。
#ifdef HHT_HAVE_GTK

struct CtrlBar {
    hht_source *src = nullptr;   // 弱引用，teardown 时置空
    GtkWidget *win = nullptr;
    GtkWidget *da = nullptr;
    GSource *timer_src = nullptr;
    unsigned long target = 0;
    int lx = -99999, ly = -99999, lw = 0;
    guint32 seek_ts = 0;
    int W = 0, H = 52;
    bool dragging = false;
    bool vol_drag = false;
};
static CtrlBar g_cb;

// OBS 33 的界面是 Qt，进程里的 GTK 从来没有 init 过（没有 GDK display connection），
// 直接 gtk_window_new 必然 abort。所以自己起一条 GTK 线程跑独立 GMainLoop，
// 所有 GTK 调用都 g_main_context_invoke 投到那条线程里执行。
static std::thread g_gtk_th;
static std::mutex g_gtk_mx;
static std::condition_variable g_gtk_cv;
static GMainContext *g_gtk_ctx = nullptr;
static bool g_gtk_started = false;

static gpointer cb_gtk_thread(gpointer) {
    int argc = 1;
    char arg0[] = "obs-hht-ctrlbar";
    char *argv[] = {arg0, nullptr};
    char **av = argv;
    if (!gtk_init_check(&argc, &av)) {
        blog(LOG_ERROR, "[hht] GTK 初始化失败，控制条不可用");
        std::lock_guard<std::mutex> lk(g_gtk_mx);
        g_gtk_cv.notify_all();
        return nullptr;
    }
    GMainContext *ctx = g_main_context_new();
    g_main_context_push_thread_default(ctx);
    GMainLoop *loop = g_main_loop_new(ctx, FALSE);
    {
        std::lock_guard<std::mutex> lk(g_gtk_mx);
        g_gtk_ctx = ctx;
    }
    g_gtk_cv.notify_all();
    blog(LOG_INFO, "[hht] GTK 控制条线程已启动");
    g_main_loop_run(loop);
    return nullptr;
}

static bool cb_gtk_ensure() {
    std::unique_lock<std::mutex> lk(g_gtk_mx);
    if (!g_gtk_started) {
        g_gtk_started = true;
        try {
            g_gtk_th = std::thread(cb_gtk_thread, nullptr);
            g_gtk_th.detach();
        } catch (...) {
            return false;
        }
    }
    g_gtk_cv.wait_for(lk, std::chrono::seconds(4), [] { return g_gtk_ctx != nullptr; });
    return g_gtk_ctx != nullptr;
}

static unsigned long cb_focus_xid() {
    Display *d = XOpenDisplay(nullptr);
    if (!d) return 0;
    Window w = 0;
    int rev = 0;
    XGetInputFocus(d, &w, &rev);
    XCloseDisplay(d);
    return (unsigned long)w;
}

// 只认 OBS 的交互窗口（标题里带“交互”），别贴到主窗口上
static bool cb_win_is_interact(unsigned long wid) {
    if (!wid) return false;
    Display *d = XOpenDisplay(nullptr);
    if (!d) return false;
    char *nm = nullptr;
    bool ok = false;
    if (XFetchName(d, (Window)wid, &nm) && nm) {
        ok = (strstr(nm, "交互") != nullptr);
        XFree(nm);
    }
    if (!ok) {
        Atom a = XInternAtom(d, "_NET_WM_NAME", True);
        if (a != None) {
            Atom t = None;
            int fmt = 0;
            unsigned long n = 0, rest = 0;
            unsigned char *p = nullptr;
            if (XGetWindowProperty(d, (Window)wid, a, 0, 256, False, AnyPropertyType, &t, &fmt,
                                   &n, &rest, &p) == Success && p) {
                ok = (strstr((char *)p, "交互") != nullptr);
                XFree(p);
            }
        }
    }
    XCloseDisplay(d);
    return ok;
}

// 每帧现找"交互"窗口，避免贴到上一次的旧窗口上
static unsigned long cb_find_interact() {
    Display *d = XOpenDisplay(nullptr);
    if (!d) return 0;
    Window root = DefaultRootWindow(d), rr, par, *kids = nullptr;
    unsigned n = 0;
    unsigned long found = 0;
    if (XQueryTree(d, root, &rr, &par, &kids, &n) && kids) {
        for (unsigned i = 0; i < n; i++) {
            char *nm = nullptr;
            bool hit = false;
            if (XFetchName(d, kids[i], &nm) && nm) {
                hit = (strstr(nm, "交互") != nullptr);
                XFree(nm);
            }
            if (!hit) {
                Atom a = XInternAtom(d, "_NET_WM_NAME", True);
                if (a != None) {
                    Atom t = None;
                    int fmt = 0;
                    unsigned long cnt = 0, rest = 0;
                    unsigned char *p = nullptr;
                    if (XGetWindowProperty(d, kids[i], a, 0, 256, False, AnyPropertyType, &t, &fmt,
                                           &cnt, &rest, &p) == Success && p) {
                        hit = (strstr((char *)p, "交互") != nullptr);
                        XFree(p);
                    }
                }
            }
            if (hit) found = (unsigned long)kids[i];
        }
        XFree(kids);
    }
    XCloseDisplay(d);
    return found;
}

static bool cb_win_geom(unsigned long wid, int *x, int *y, int *w, int *h) {
    if (!wid) return false;
    Display *d = XOpenDisplay(nullptr);
    if (!d) return false;
    XWindowAttributes at;
    bool ok = XGetWindowAttributes(d, (Window)wid, &at) == 1;
    int ax = 0, ay = 0;
    Window ch = 0;
    if (ok) XTranslateCoordinates(d, (Window)wid, DefaultRootWindow(d), 0, 0, &ax, &ay, &ch);
    XCloseDisplay(d);
    if (!ok || at.map_state != IsViewable) return false;
    *x = ax; *y = ay; *w = at.width; *h = at.height;
    return *w > 120 && *h > 90;
}

static float cb_media_len(hht_source *s, int pg) {
    if (!s || !s->deck || pg < 0 || pg >= (int)s->deck->pages.size()) return 0.f;
    const hht::DeckMedia &m = s->deck->pages[pg].media;
    return m.has_video ? m.video_ms : m.audio_ms;
}

static float cb_media_pos(hht_source *s, int pg) {
    if (!s || !s->deck || pg < 0 || pg >= (int)s->deck->pages.size()) return 0.f;
    float t = s->elapsed_ms.load() - deck_page_start_ms(*s->deck, pg);
    if (t < 0.f) t = 0.f;
    const float len = cb_media_len(s, pg);
    if (len > 0.f && t > len) t = len;
    return t;
}

static void cb_fmt(char *out, size_t n, float ms) {
    int t = (int)(ms / 1000.f);
    if (t < 0) t = 0;
    snprintf(out, n, "%d:%02d", t / 60, t % 60);
}

// 布局常量（都相对窗口宽高算）
static void cb_round_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI_2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI_2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI_2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, M_PI + M_PI_2);
    cairo_close_path(cr);
}

static double cb_track_x0() { return 42; }
static double cb_track_x1() { return (g_cb.W > 260) ? g_cb.W - 180 : g_cb.W * 0.6; }
static double cb_vol_x0() { return g_cb.W - 104; }
static double cb_vol_x1() { return g_cb.W - 44; }

static gboolean cb_draw(GtkWidget *w, cairo_t *cr, gpointer) {
    GtkAllocation a;
    gtk_widget_get_allocation(w, &a);
    const double W = a.width, H = a.height;
    g_cb.W = (int)W;
    g_cb.H = (int)H;
    auto *s = g_cb.src;
    const double cy = H * 0.5;
    // 背板
    cb_round_rect(cr, 0.5, 0.5, W - 1, H - 1, 10);
    cairo_set_source_rgba(cr, 0.055, 0.063, 0.078, 0.93);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.13);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    // 播放/暂停
    const double px = 22, pr = 7.5;
    cairo_set_source_rgba(cr, 1, 1, 1, 0.96);
    if (s && s->paused.load()) {
        cairo_move_to(cr, px - pr * 0.52, cy - pr);
        cairo_line_to(cr, px - pr * 0.52, cy + pr);
        cairo_line_to(cr, px + pr * 0.95, cy);
        cairo_close_path(cr);
        cairo_fill(cr);
    } else {
        cairo_rectangle(cr, px - pr * 0.70, cy - pr, pr * 0.50, pr * 2);
        cairo_rectangle(cr, px + pr * 0.20, cy - pr, pr * 0.50, pr * 2);
        cairo_fill(cr);
    }

    // 进度条
    const double x0 = cb_track_x0(), x1 = cb_track_x1();
    const float len = cb_media_len(s, cur_page(s));
    float p = len > 0.f ? cb_media_pos(s, cur_page(s)) / len : 0.f;
    if (p < 0) p = 0;
    if (p > 1) p = 1;
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_width(cr, 5);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.20);
    cairo_move_to(cr, x0, cy);
    cairo_line_to(cr, x1, cy);
    cairo_stroke(cr);
    const double kx = x0 + (x1 - x0) * p;
    cairo_set_source_rgba(cr, 0.20, 0.75, 0.95, 1.0);
    cairo_move_to(cr, x0, cy);
    cairo_line_to(cr, kx, cy);
    cairo_stroke(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, 1);
    cairo_arc(cr, kx, cy, 6, 0, 2 * M_PI);
    cairo_fill(cr);

    // 时间
    char ta[32], tb[32], txt[80];
    cb_fmt(ta, sizeof(ta), cb_media_pos(s, cur_page(s)));
    cb_fmt(tb, sizeof(tb), len);
    snprintf(txt, sizeof(txt), "%s / %s", ta, tb);
    cairo_select_font_face(cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 12);
    cairo_text_extents_t te;
    cairo_text_extents(cr, txt, &te);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.88);
    cairo_move_to(cr, W - 112 - te.x_advance, cy + te.height * 0.5);
    cairo_show_text(cr, txt);

    // 音量条
    const double vx0 = cb_vol_x0(), vx1 = cb_vol_x1();
    float vol = s ? (float)s->media_vol.load() / 100.f : 1.f;
    if (vol < 0.f) vol = 0.f;
    if (vol > 1.f) vol = 1.f;
    cairo_set_line_width(cr, 3);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.20);
    cairo_move_to(cr, vx0, cy);
    cairo_line_to(cr, vx1, cy);
    cairo_stroke(cr);
    const double vxp = vx0 + (vx1 - vx0) * vol;
    cairo_set_source_rgba(cr, 1, 1, 1, 0.85);
    cairo_move_to(cr, vx0, cy);
    cairo_line_to(cr, vxp, cy);
    cairo_stroke(cr);
    cairo_arc(cr, vxp, cy, 3.5, 0, 2 * M_PI);
    cairo_fill(cr);

    // 喇叭
    const double mx = W - 20, mr = 7;
    const bool mute = (s && s->media_vol.load() <= 0);
    cairo_set_source_rgba(cr, 1, 1, 1, (mute ? 0.45 : 0.92));
    cairo_rectangle(cr, mx - mr * 1.1, cy - mr * 0.33, mr * 0.48, mr * 0.66);
    cairo_fill(cr);
    cairo_move_to(cr, mx - mr * 0.62, cy - mr * 0.33);
    cairo_line_to(cr, mx - mr * 0.62, cy + mr * 0.33);
    cairo_line_to(cr, mx + mr * 0.12, cy + mr * 0.95);
    cairo_line_to(cr, mx + mr * 0.12, cy - mr * 0.95);
    cairo_close_path(cr);
    cairo_fill(cr);
    if (mute) {
        cairo_set_source_rgba(cr, 0.95, 0.35, 0.30, 0.95);
        cairo_set_line_width(cr, 2.0);
        cairo_move_to(cr, mx + mr * 0.35, cy - mr * 0.6);
        cairo_line_to(cr, mx + mr * 1.1, cy + mr * 0.6);
        cairo_stroke(cr);
    } else {
        cairo_set_line_width(cr, 1.7);
        cairo_arc(cr, mx + mr * 0.05, cy, mr * 0.62, -0.9, 0.9);
        cairo_stroke(cr);
    }
    return TRUE;
}

static void cb_set_vol(double x) {
    auto *s = g_cb.src;
    if (!s) return;
    const double x0 = cb_vol_x0(), x1 = cb_vol_x1();
    double p = (x - x0) / (x1 - x0);
    if (p < 0) p = 0;
    if (p > 1) p = 1;
    s->media_vol = (int)(p * 100.0 + 0.5);
}

static void cb_seek_to_x(double x) {
    auto *s = g_cb.src;
    if (!s || !s->deck) return;
    const double x0 = cb_track_x0(), x1 = cb_track_x1();
    double p = (x - x0) / (x1 - x0);
    if (p < 0) p = 0;
    if (p > 1) p = 1;
    const int pg = cur_page(s);
    const float len = cb_media_len(s, pg);
    if (len <= 0.f) return;
    const guint32 now = (guint32)(g_get_monotonic_time() / 1000);
    if (now - g_cb.seek_ts < 250) return;   // 拖动节流
    g_cb.seek_ts = now;
    goto_time(s, deck_page_start_ms(*s->deck, pg) + (float)p * len, true);
}

static gboolean cb_button(GtkWidget *w, GdkEventButton *e, gpointer) {
    const double W = g_cb.W;
    blog(LOG_INFO, "[hht] 控制条事件 type=%d x=%.1f y=%.1f W=%d", (int)e->type, e->x, e->y, g_cb.W);
    if (e->type == GDK_BUTTON_PRESS) {
        if (e->x < 38) {
            if (g_cb.src) toggle_pause(g_cb.src);
        } else if (e->x >= cb_vol_x0() - 10 && e->x <= cb_vol_x1() + 10) {
            g_cb.vol_drag = true;
            cb_set_vol(e->x);
        } else if (e->x >= W - 32 && e->x <= W - 8) {  // 只认喇叭图标本身
            if (g_cb.src) {
                const bool mute = g_cb.src->media_vol.load() > 0;
                g_cb.src->media_vol = mute ? 0 : 100;
                blog(LOG_INFO, "[hht] 交互：%s", mute ? "媒体静音" : "媒体恢复音量");
            }
        } else if (e->x >= cb_track_x0() - 12 && e->x <= cb_track_x1() + 12) {
            g_cb.dragging = true;
            g_cb.seek_ts = 0;
            cb_seek_to_x(e->x);
        }
        gtk_widget_queue_draw(w);
        return TRUE;
    }
    if (e->type == GDK_BUTTON_RELEASE) {
        g_cb.vol_drag = false;
        if (g_cb.dragging) {
            g_cb.dragging = false;
            g_cb.seek_ts = 0;
            cb_seek_to_x(e->x);
        }
        return TRUE;
    }
    return FALSE;
}

static gboolean cb_motion(GtkWidget *w, GdkEventMotion *e, gpointer) {
    if (g_cb.dragging) cb_seek_to_x(e->x);
    if (g_cb.vol_drag) cb_set_vol(e->x);
    return TRUE;
}

static gboolean cb_tick(gpointer) {
    auto *s = g_cb.src;
    if (!s || !g_cb.win) return G_SOURCE_REMOVE;

    if (!g_show_bar.load()) {
        if (gtk_widget_get_visible(g_cb.win)) gtk_widget_hide(g_cb.win);
        return G_SOURCE_CONTINUE;
    }

    int x = 0, y = 0, w = 0, h = 0;
    const bool vis = cb_win_geom(g_cb.target, &x, &y, &w, &h);
    const int pg = cur_page(s);
    const float len = cb_media_len(s, pg);
    if (!vis || len <= 0.f) {
        if (gtk_widget_get_visible(g_cb.win)) gtk_widget_hide(g_cb.win);
        return G_SOURCE_CONTINUE;
    }

    // 控制条挂在"这个媒体元素"自己身上（WPS 放映里放音乐那样），不是通栏
    const int sw = s->deck->w > 0 ? s->deck->w : 1280;
    const int sh = s->deck->h > 0 ? s->deck->h : 720;
    const float scale = std::min((float)w / (float)sw, (float)h / (float)sh);
    const float dw = sw * scale, dh = sh * scale;
    const int ox = x + (int)((w - dw) * 0.5f);
    const int oy = y + (int)((h - dh) * 0.5f);
    const hht::DeckMedia &m = s->deck->pages[pg].media;
    const int ex = ox + (int)(m.vx * scale);
    const int ey = oy + (int)(m.vy * scale);
    const int ew = (int)(m.vw * scale);
    const int eh = (int)(m.vh * scale);

    int bw = (int)(ew * 1.6f);
    if (bw > 880) bw = 880;
    if (bw < 420) bw = 420;
    const int bh = 34;
    const int bx_raw = ex + (ew - bw) / 2;
    int bx = bx_raw;
    if (bx < x + 4) bx = x + 4;
    if (bx > x + w - bw - 4) bx = x + w - bw - 4;

    int by = ey + eh + 8;                     // 优先挂在元素正下方
    if (by + bh > y + h - 6) by = ey - bh - 8;  // 下方没地方 → 挂上方
    if (by < y + 4) by = ey + eh - bh - 6;      // 上方也没地方 → 贴元素内底边
    if (by < y + 4) by = y + 4;
    if (bx != g_cb.lx || by != g_cb.ly || bw != g_cb.lw) {
        gtk_widget_set_size_request(g_cb.da, bw, bh);
        gtk_window_resize(GTK_WINDOW(g_cb.win), bw, bh);
        gtk_window_move(GTK_WINDOW(g_cb.win), bx, by);
        g_cb.lx = bx; g_cb.ly = by; g_cb.lw = bw; g_cb.H = bh;
        blog(LOG_INFO, "[hht] 控制条布局：窗口(%d,%d %dx%d) 元素(%d,%d %dx%d) → 条(%d,%d %dx%d)",
             x, y, w, h, ex, ey, ew, eh, bx, by, bw, bh);
    }
    if (!gtk_widget_get_visible(g_cb.win)) gtk_widget_show_all(g_cb.win);
    gtk_widget_queue_draw(g_cb.da);
    return G_SOURCE_CONTINUE;
}

static void cb_build() {
    if (g_cb.win) return;
    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(win), TRUE);  // 必须可 resize，否则 gtk_window_resize 无效
    gtk_window_set_keep_above(GTK_WINDOW(win), TRUE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(win), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(win), TRUE);
    gtk_window_set_accept_focus(GTK_WINDOW(win), FALSE);  // 不抢焦点
    gtk_window_set_type_hint(GTK_WINDOW(win), GDK_WINDOW_TYPE_HINT_UTILITY);
    gtk_widget_set_app_paintable(win, TRUE);

    GtkWidget *da = gtk_drawing_area_new();
    gtk_widget_add_events(da, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK);
    g_signal_connect(da, "draw", G_CALLBACK(cb_draw), nullptr);
    g_signal_connect(da, "button-press-event", G_CALLBACK(cb_button), nullptr);
    g_signal_connect(da, "button-release-event", G_CALLBACK(cb_button), nullptr);
    g_signal_connect(da, "motion-notify-event", G_CALLBACK(cb_motion), nullptr);
    gtk_container_add(GTK_CONTAINER(win), da);
    gtk_window_set_default_size(GTK_WINDOW(win), 420, 34);

    g_cb.win = win;
    g_cb.da = da;
}

static gboolean cb_attach_idle(gpointer data) {
    auto *s = (hht_source *)data;
    if (g_cb.src != s || !s) return G_SOURCE_REMOVE;  // 期间被销毁了
    cb_build();
    if (!g_cb.win) return G_SOURCE_REMOVE;
    if (!g_cb.timer_src) {  // 必须挂到 GTK 线程的 thread-default context 上
        GSource *ts = g_timeout_source_new(200);
        g_source_set_callback(ts, cb_tick, nullptr, nullptr);
        g_source_attach(ts, g_gtk_ctx);
        g_cb.timer_src = ts;
    }
    gtk_widget_show_all(g_cb.win);
    cb_tick(nullptr);
    blog(LOG_INFO, "[hht] 控制条已挂到交互窗口（XID 0x%lx）", g_cb.target);
    return G_SOURCE_REMOVE;
}

// 可在任意线程调用：GTK 操作全部投递到专用 GTK 线程
static void ctrl_bar_attach(hht_source *s) {
    if (!s->deck) return;
    const unsigned long xid = cb_focus_xid();
    if (!xid) return;
    if (!cb_win_is_interact(xid)) return;  // 拿到的是别的窗口，等交互窗口自己报焦点
    if (!cb_gtk_ensure()) return;
    g_cb.target = xid;
    g_cb.src = s;
    g_main_context_invoke(g_gtk_ctx, cb_attach_idle, s);
}

static gboolean cb_teardown_idle(gpointer) {
    if (g_cb.timer_src) {
        g_source_destroy(g_cb.timer_src);
        g_source_unref(g_cb.timer_src);
        g_cb.timer_src = nullptr;
    }
    if (g_cb.win && gtk_widget_get_visible(g_cb.win)) gtk_widget_hide(g_cb.win);
    return G_SOURCE_REMOVE;
}

static void ctrl_bar_teardown(hht_source *s) {
    if (g_cb.src != s) return;
    g_cb.src = nullptr;
    if (g_gtk_ctx) g_main_context_invoke(g_gtk_ctx, cb_teardown_idle, nullptr);
}

#else  // 没有 GTK 时退化为空实现

static void ctrl_bar_attach(hht_source *s) { (void)s; }
static void ctrl_bar_teardown(hht_source *s) { (void)s; }

#endif
