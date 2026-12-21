// deck.cpp —— 读 xxx.deck 目录（manifest.json + PNG 帧）
#include "deck.hpp"

#include <cmath>
#include <cstring>
#include "png_decode.hpp"
#include "media_player.hpp"

#include <algorithm>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#ifdef _WIN32
#include <direct.h>
#define PATH_SEP "\\"
#else
#define PATH_SEP "/"
#endif

namespace hht {

static bool read_file(const std::string &path, std::string &out) {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return false; }
    out.assign((size_t)sz, '\0');
    size_t got = sz ? fread(&out[0], 1, (size_t)sz, f) : 0;
    fclose(f);
    out.resize(got);
    return true;
}

// 极简 JSON 取值：够读我们自己生成的 manifest.json，不求通用
static std::string json_str(const std::string &s, size_t from, const char *key, size_t *at = nullptr) {
    std::string needle = std::string("\"") + key + "\"";
    size_t p = s.find(needle, from);
    if (p == std::string::npos) return std::string();
    p = s.find(':', p + needle.size());
    if (p == std::string::npos) return std::string();
    p = s.find('"', p);
    if (p == std::string::npos) return std::string();
    size_t q = s.find('"', p + 1);
    if (q == std::string::npos) return std::string();
    if (at) *at = q;
    return s.substr(p + 1, q - p - 1);
}

static double json_num(const std::string &s, size_t from, const char *key, size_t *at = nullptr) {
    std::string needle = std::string("\"") + key + "\"";
    size_t p = s.find(needle, from);
    if (p == std::string::npos) return 0.0;
    p = s.find(':', p + needle.size());
    if (p == std::string::npos) return 0.0;
    if (at) *at = p;
    return atof(s.c_str() + p + 1);
}

bool is_deck_dir(const char *path) {
    std::string p = path ? path : "";
    if (p.empty()) return false;
    std::string m = p + PATH_SEP "manifest.json";
    FILE *f = fopen(m.c_str(), "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

bool load_deck(const char *dir, Deck &out, std::string &err) {
    if (!dir) { err = "路径为空"; return false; }
    std::string base = dir;
    std::string text;
    if (!read_file(base + PATH_SEP "manifest.json", text)) {
        err = "没有找到 manifest.json";
        return false;
    }

    out = Deck();
    out.title = json_str(text, 0, "title");
    out.source = json_str(text, 0, "source");
    out.w = (int)json_num(text, 0, "w");
    out.h = (int)json_num(text, 0, "h");

    size_t pagesAt = text.find("\"pages\"");
    if (pagesAt == std::string::npos) { err = "manifest 里没有 pages"; return false; }

    size_t p = pagesAt;
    while (true) {
        size_t objStart = text.find('{', p);
        if (objStart == std::string::npos) break;
        size_t objEnd = text.find('}', objStart);
        if (objEnd == std::string::npos) break;
        std::string obj = text.substr(objStart, objEnd - objStart + 1);

        std::string img = json_str(obj, 0, "img");
        double ms = json_num(obj, 0, "ms");
        if (!img.empty()) {
            DeckPage dp;
            dp.ms = ms > 0 ? (float)ms : 5000.f;
            std::string full = base + PATH_SEP + img;
            std::string pe;
            if (!png_file_to_image(full.c_str(), dp.img, pe)) {
                err = "帧读取失败: " + full + " (" + pe + ")";
                return false;
            }
            out.pages.push_back(std::move(dp));
        }
        p = objEnd + 1;
        size_t next = text.find('{', p);
        if (next == std::string::npos) break;
        // 只吃 pages 数组里的对象
        size_t close = text.find(']', p);
        if (close != std::string::npos && next > close) break;
        p = next;
    }

    if (out.pages.empty()) { err = "deck 里没有任何帧"; return false; }
    if (out.w <= 0) out.w = out.pages.front().img.w;
    if (out.h <= 0) out.h = out.pages.front().img.h;
    return true;
}

bool render_deck(const Deck &deck, float ms, int outW, int outH, Image &out, std::string &err) {
    if (outW <= 0 || outH <= 0) { err = "输出尺寸非法"; return false; }
    int pi = deck.page_at(ms);
    if (pi < 0 || pi >= (int)deck.pages.size()) { err = "页号越界"; return false; }
    const Image &src = deck.pages[pi].img;
    if (!src.ok()) { err = "该页图像无效"; return false; }

    out.fill(outW, outH, 0, 0, 0, 255);

    // 等比铺满 + 居中（讲稿是 16:9，输出不是同比例时留黑边）
    float s = std::min((float)outW / src.w, (float)outH / src.h);
    int dw = (int)(src.w * s + 0.5f), dh = (int)(src.h * s + 0.5f);
    int ox = (outW - dw) / 2, oy = (outH - dh) / 2;

    // 双线性缩放（保持文字边缘不发虚）
    for (int y = 0; y < dh; y++) {
        int ty = oy + y;
        if (ty < 0 || ty >= outH) continue;
        float sy = (y + 0.5f) / s - 0.5f;
        if (sy < 0) sy = 0;
        int y0 = (int)sy, y1 = std::min(y0 + 1, src.h - 1);
        float fy = sy - y0;
        uint8_t *dst = out.rgba.data() + ((size_t)ty * outW + std::max(0, ox)) * 4;
        for (int x = 0; x < dw; x++) {
            int tx = ox + x;
            if (tx < 0 || tx >= outW) continue;
            float sx = (x + 0.5f) / s - 0.5f;
            if (sx < 0) sx = 0;
            int x0 = (int)sx, x1 = std::min(x0 + 1, src.w - 1);
            float fx = sx - x0;
            const uint8_t *p00 = src.rgba.data() + ((size_t)y0 * src.w + x0) * 4;
            const uint8_t *p10 = src.rgba.data() + ((size_t)y0 * src.w + x1) * 4;
            const uint8_t *p01 = src.rgba.data() + ((size_t)y1 * src.w + x0) * 4;
            const uint8_t *p11 = src.rgba.data() + ((size_t)y1 * src.w + x1) * 4;
            for (int c = 0; c < 3; c++) {
                float v0 = p00[c] * (1 - fx) + p10[c] * fx;
                float v1 = p01[c] * (1 - fx) + p11[c] * fx;
                dst[x * 4 + c] = (uint8_t)(v0 * (1 - fy) + v1 * fy + 0.5f);
            }
            dst[x * 4 + 3] = 255;
        }
    }
    return true;
}

int Deck::page_at(float t, float *localMs) const {
    if (pages.empty()) return -1;
    if (t < 0) t = 0;
    float acc = 0.f;
    for (size_t i = 0; i < pages.size(); i++) {
        if (t < acc + pages[i].ms) {
            if (localMs) *localMs = t - acc;
            return (int)i;
        }
        acc += pages[i].ms;
    }
    if (localMs) *localMs = pages.back().ms;
    return (int)pages.size() - 1;
}


static bool ends_with_ci(const std::string &s, const char *suf) {
    size_t n = strlen(suf);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; i++) {
        char a = (char)tolower((unsigned char)s[s.size() - n + i]);
        char b = (char)tolower((unsigned char)suf[i]);
        if (a != b) return false;
    }
    return true;
}

bool is_enbx(const char *path) { return path && ends_with_ci(path, ".enbx"); }

bool load_enbx(const char *path, Deck &out, std::string &err, const char *cache_root) {
    out = Deck();
    std::vector<Image> pages;
    int w = 0, h = 0;
    if (!load_enbx_pages(path, pages, w, h, err)) return false;
    out.w = w;
    out.h = h;
    out.source = path;
    std::string base = path;
    size_t sl = base.find_last_of("/\\");
    if (sl != std::string::npos) base = base.substr(sl + 1);
    size_t dot = base.find_last_of('.');
    out.title = (dot == std::string::npos) ? base : base.substr(0, dot);
    for (auto &im : pages) {
        DeckPage dp;
        dp.img = std::move(im);
        dp.ms = 5000.f;
        out.pages.push_back(std::move(dp));
    }

    // 页内音视频：抽资源 → 探测时长 → 按媒体长度撑开该页停留时间
    std::vector<EnbxMediaItem> media;
    std::string merr;
    if (load_enbx_media(path, cache_root, media, merr)) {
        for (auto &m : media) {
            if (m.page < 0 || m.page >= (int)out.pages.size()) continue;
            DeckPage &dp = out.pages[m.page];
            double dur = probe_duration_sec(m.local);  // 秒，失败 -1
            float dur_ms = dur > 0 ? (float)(dur * 1000.0) : 0.f;
            if (m.video) {
                if (dp.media.has_video) continue;  // 一页多视频只认第一个
                dp.media.has_video = true;
                dp.media.video_file = m.local;
                dp.media.vx = m.x;
                dp.media.vy = m.y;
                dp.media.vw = m.w;
                dp.media.vh = m.h;
                dp.media.clip_ms = m.clip_ms;
                dp.media.video_ms = dur_ms;
                dp.media.volume = m.volume;
                dp.media.autoplay = m.autoplay;
                dp.media.loop = m.loop;
            } else {
                if (dp.media.has_audio) continue;
                dp.media.has_audio = true;
                dp.media.audio_file = m.local;
                // 音频图标的矩形也存下来：控制条要挂在它自己下面
                dp.media.vx = m.x;
                dp.media.vy = m.y;
                dp.media.vw = m.w;
                dp.media.vh = m.h;
                dp.media.a_clip_ms = m.clip_ms;
                dp.media.audio_ms = dur_ms;
                dp.media.volume = m.volume;
                dp.media.autoplay = m.autoplay;
                dp.media.loop = m.loop;
            }
            // 页面要留够播放时间：媒体长度 + 0.3 s，最少 5 s，最多 5 分钟
            float need = dur_ms > 0 ? dur_ms + 300.f : 5000.f;
            if (need < 5000.f) need = 5000.f;
            if (need > 300000.f) need = 300000.f;
            if (need > dp.ms) dp.ms = need;
        }
    } else if (!merr.empty()) {
        // 媒体解析失败不影响静态帧播放
        fprintf(stderr, "[enbx] 媒体解析失败（不影响页图播放）: %s\n", merr.c_str());
    }

    // 页面转场 + 对象动画（解析不出来就当没有，绝不影响静态播放）
    std::vector<PageAnim> anims;
    std::string aerr;
    if (load_enbx_anim(path, anims, aerr)) {
        for (size_t i = 0; i < anims.size() && i < out.pages.size(); i++) {
            out.pages[i].trans = anims[i].trans;
            out.pages[i].bg = anims[i].bg;
            out.pages[i].patches = std::move(anims[i].patches);
        }
    } else if (!aerr.empty()) {
        fprintf(stderr, "[enbx] 动画解析失败（不影响页图播放）: %s\n", aerr.c_str());
    }
    return true;
}
// ───────────────────── 对象动画合成 ─────────────────────
// .enbx 里每页只有一张整页图，动画元素是图里的一块像素。
// 所以做法是：先把动画元素的矩形用页面底色挖掉得到"底图"，再把裁出来的那块
// 按当前进度（透明度/位移/缩放/旋转/条带揭示）贴回去。

static void fill_rect(Image &im, float xf, float yf, float wf, float hf, uint32_t rgba) {
    int x0 = (int)floorf(xf), y0 = (int)floorf(yf);
    int x1 = (int)ceilf(xf + wf), y1 = (int)ceilf(yf + hf);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > im.w) x1 = im.w;
    if (y1 > im.h) y1 = im.h;
    const uint8_t r = (uint8_t)(rgba & 0xFF), g = (uint8_t)((rgba >> 8) & 0xFF);
    const uint8_t b = (uint8_t)((rgba >> 16) & 0xFF), a = (uint8_t)((rgba >> 24) & 0xFF);
    for (int y = y0; y < y1; y++) {
        uint8_t *row = im.rgba.data() + ((size_t)y * im.w + x0) * 4;
        for (int x = x0; x < x1; x++) {
            row[0] = r; row[1] = g; row[2] = b; row[3] = a;
            row += 4;
        }
    }
}

static Image crop_patch(const Image &src, const AnimPatch &pt) {
    Image o;
    int x0 = (int)floorf(pt.x), y0 = (int)floorf(pt.y);
    int w = (int)ceilf(pt.w), h = (int)ceilf(pt.h);
    if (x0 < 0) { w += x0; x0 = 0; }
    if (y0 < 0) { h += y0; y0 = 0; }
    if (x0 + w > src.w) w = src.w - x0;
    if (y0 + h > src.h) h = src.h - y0;
    if (w <= 0 || h <= 0) return o;
    o.fill(w, h, 0, 0, 0, 0);
    for (int y = 0; y < h; y++)
        memcpy(o.rgba.data() + (size_t)y * w * 4, src.rgba.data() + ((size_t)(y0 + y) * src.w + x0) * 4,
               (size_t)w * 4);
    return o;
}

// 揭示顺序：行/列号的稳定伪随机排序，让"随机线条"效果看起来是随机的而不是自上而下
static float reveal_rank(unsigned idx) {
    unsigned h = idx * 2654435761u;
    h ^= h >> 13;
    h *= 0x27d4eb2du;
    h ^= h >> 15;
    return (float)(h % 10007u) / 10007.f;
}

static void draw_patch(Image &dst, const Image &src, const AnimPatch &pt, const PatchState &st) {
    if (!src.ok()) return;
    const float sw = (float)src.w, sh = (float)src.h;
    const float cx = pt.x + pt.w * 0.5f + st.dx;
    const float cy = pt.y + pt.h * 0.5f + st.dy;
    const float rad = st.rot * 3.14159265358979f / 180.f;
    const float cs = cosf(rad), sn = sinf(rad);
    const float hw = pt.w * 0.5f * (st.sx == 0.f ? 0.0001f : st.sx);
    const float hh = pt.h * 0.5f * (st.sy == 0.f ? 0.0001f : st.sy);
    const float ex = fabsf(hw * cs) + fabsf(hh * sn);
    const float ey = fabsf(hw * sn) + fabsf(hh * cs);
    int x0 = (int)floorf(cx - ex), x1 = (int)ceilf(cx + ex);
    int y0 = (int)floorf(cy - ey), y1 = (int)ceilf(cy + ey);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > dst.w) x1 = dst.w;
    if (y1 > dst.h) y1 = dst.h;
    const float inv_sx = 1.f / (st.sx == 0.f ? 0.0001f : st.sx);
    const float inv_sy = 1.f / (st.sy == 0.f ? 0.0001f : st.sy);

    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            const float px = (float)x + 0.5f - cx, py = (float)y + 0.5f - cy;
            const float u = (px * cs + py * sn) * inv_sx;   // 逆旋转到元素局部坐标
            const float v = (-px * sn + py * cs) * inv_sy;
            const float su = (u + pt.w * 0.5f) / pt.w * sw;
            const float sv = (v + pt.h * 0.5f) / pt.h * sh;
            if (su < 0.f || sv < 0.f || su >= sw || sv >= sh) continue;
            if (st.reveal < 0.999f) {
                const float t = (st.reveal_dir == 0) ? (sv / sh) : (su / sw);
                const unsigned idx = (unsigned)(t * 63.f);
                if (reveal_rank(idx) > st.reveal) continue;
            }
            const int ix = (int)su, iy = (int)sv;
            const uint8_t *sp = src.rgba.data() + ((size_t)iy * src.w + ix) * 4;
            if (sp[3] == 0) continue;
            uint8_t *dp = dst.rgba.data() + ((size_t)y * dst.w + x) * 4;
            const float a = (float)sp[3] / 255.f * st.alpha;
            if (a <= 0.004f) continue;
            const float ia = 1.f - a;
            dp[0] = (uint8_t)(sp[0] * a + dp[0] * ia);
            dp[1] = (uint8_t)(sp[1] * a + dp[1] * ia);
            dp[2] = (uint8_t)(sp[2] * a + dp[2] * ia);
            dp[3] = (uint8_t)(sp[3] * a + dp[3] * ia);
        }
    }
}

bool compose_page(const DeckPage &p, const std::vector<PatchState> &states, Image &out) {
    if (!p.img.ok()) return false;
    const int n = (int)p.patches.size();
    if (n == 0) { out = p.img; return true; }

    if (!p.backdrop.ok()) {
        Image bd = p.img;
        for (auto &pt : p.patches) fill_rect(bd, pt.x, pt.y, pt.w, pt.h, p.bg);
        p.backdrop = std::move(bd);
    }
    if ((int)p.patch_img.size() != n) {
        p.patch_img.clear();
        p.patch_img.reserve(n);
        for (auto &pt : p.patches) p.patch_img.push_back(crop_patch(p.img, pt));
    }

    out = p.backdrop;
    for (int i = 0; i < n; i++) {
        const PatchState st = (i < (int)states.size()) ? states[i] : PatchState();
        if (!st.visible || st.alpha <= 0.004f) continue;
        draw_patch(out, p.patch_img[i], p.patches[i], st);
    }
    return true;
}

// ───────────────────── 动画时间轴 ─────────────────────
static float patch_trigger(const AnimPatch &pt) {
    // 同一个元素上的多条动画（如"旋转淡入 + 旋转"）以点击优先
    for (auto &k : pt.keys)
        if (k.trigger == 0) return 0.f;
    return pt.keys.empty() ? 0.f : (float)pt.keys[0].trigger;
}

static float patch_end(const AnimPatch &pt, float start) {
    float mx = 0.f;
    for (auto &k : pt.keys) {
        float e = (k.delay_ms + k.dur_ms) * 3.f;  // 3 倍余量：减速曲线收尾
        if (e > mx) mx = e;
    }
    return start + mx;
}

static void auto_release(const DeckPage &p, AnimTimeline &tl, float t0) {
    int i = tl.released;
    while (i < (int)p.patches.size()) {
        if (patch_trigger(p.patches[i]) == 0.f) break;  // 点击动画：等用户
        float s = (i == 0) ? t0 : (patch_trigger(p.patches[i]) == 1.f ? tl.start_ms[i - 1]
                                                                     : patch_end(p.patches[i - 1], tl.start_ms[i - 1]));
        tl.start_ms[i] = s;
        i++;
        tl.released = i;
    }
}

void anim_reset(const DeckPage &p, AnimTimeline &tl) {
    tl.released = 0;
    tl.start_ms.assign(p.patches.size(), -1.f);
    if (p.patches.empty()) return;
    auto_release(p, tl, 0.f);
}

bool anim_advance(const DeckPage &p, AnimTimeline &tl, float now_ms) {
    if (tl.released >= (int)p.patches.size()) return false;
    if (patch_trigger(p.patches[tl.released]) != 0.f) { auto_release(p, tl, now_ms); return true; }
    tl.start_ms[tl.released] = now_ms;
    tl.released++;
    auto_release(p, tl, now_ms);
    return true;
}

bool anim_busy(const DeckPage &p, const AnimTimeline &tl, float now_ms) {
    if (p.patches.empty()) return false;
    if (tl.released < (int)p.patches.size()) return true;
    for (size_t i = 0; i < p.patches.size(); i++) {
        if (tl.start_ms[i] < 0.f) return true;
        if (now_ms < patch_end(p.patches[i], tl.start_ms[i]) - 1.f) return true;
    }
    return false;
}

bool anim_playing(const DeckPage &p, const AnimTimeline &tl, float now_ms) {
    for (size_t i = 0; i < p.patches.size(); i++) {
        if (i >= tl.start_ms.size() || tl.start_ms[i] < 0.f) continue;
        for (auto &k : p.patches[i].keys) {
            if (now_ms < tl.start_ms[i] + k.delay_ms + k.dur_ms) return true;
        }
    }
    return false;
}

void anim_states(const DeckPage &p, const AnimTimeline &tl, float now_ms, std::vector<PatchState> &out) {
    out.assign(p.patches.size(), PatchState());
    for (size_t i = 0; i < p.patches.size(); i++) {
        PatchState &st = out[i];
        const float s0 = (i < tl.start_ms.size()) ? tl.start_ms[i] : -1.f;
        if (s0 < 0.f) { st.visible = false; continue; }
        for (auto &k : p.patches[i].keys) {
            float t = now_ms - s0 - k.delay_ms;
            float pr = k.dur_ms > 0.f ? t / k.dur_ms : 1.f;
            if (pr < 0.f) pr = 0.f;
            if (pr > 1.f) pr = 1.f;
            const float v = k.v0 + (k.v1 - k.v0) * pr;
            if (k.type == "FadeIn") {
                st.alpha = v;
            } else if (k.type == "FadeOut") {
                st.alpha = 1.f - v;
            } else if (k.type == "TranslateIn") {
                st.dx = k.tx * (1.f - pr);
                st.dy = k.ty * (1.f - pr);
                st.alpha *= pr;
            } else if (k.type == "ScaleIn" || k.type == "GrowIn" || k.type == "ZoomIn") {
                st.sx = k.s0x + (k.s1x - k.s0x) * pr;
                st.sy = k.s0y + (k.s1y - k.s0y) * pr;
                st.alpha *= pr;
            } else if (k.type == "RotationIn") {
                st.rot = v;
            } else if (k.type == "RotationFadeIn") {
                st.alpha = v;
            } else if (k.type == "RandomizedLinesInEffect") {
                st.reveal = 1.f - v;
                st.reveal_dir = (k.direction == "Horizontal") ? 0 : 1;
            }
        }
    }
}

}  // namespace hht
