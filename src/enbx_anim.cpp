// enbx_anim.cpp —— 解析 Slides/Slide_N.xml 里的页面转场与对象动画
//
// 这里刻意用最小的字符串扫描而不是引入 XML 库：课件 XML 由希沃固定生成，
// 结构稳定，标签都是不带属性的尖括号形式。解析失败一律按"无动画"降级，
// 绝不能让页面因为动画解析不出来而丢元素。
#include "enbx_anim.hpp"

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <algorithm>
#include <cstdio>
#include <cstring>

#include "hht_core.hpp"

namespace hht {
namespace {

// 取 <tag>值</tag>；返回 def 表示没有
static std::string str_of(const std::string &s, size_t from, size_t to, const char *tag,
                          const std::string &def = "") {
    std::string open = std::string("<") + tag + ">";
    size_t p = s.find(open, from);
    if (p == std::string::npos || p >= to) return def;
    p += open.size();
    size_t q = s.find(std::string("</") + tag + ">", p);
    if (q == std::string::npos || q > to) return def;
    return s.substr(p, q - p);
}

static bool has_tag(const std::string &s, size_t from, size_t to, const char *tag) {
    size_t p = s.find(std::string("<") + tag + ">", from);
    return p != std::string::npos && p < to;
}

static float num_of(const std::string &s, size_t from, size_t to, const char *tag, float def) {
    std::string v = str_of(s, from, to, tag);
    if (v.empty()) return def;
    char *end = nullptr;
    double d = strtod(v.c_str(), &end);
    if (end == v.c_str() || std::isnan(d)) return def;
    return (float)d;
}

// "x,y" → 两数
static void pair_of(const std::string &v, float &a, float &b) {
    size_t c = v.find(',');
    if (c == std::string::npos) return;
    a = (float)atof(v.substr(0, c).c_str());
    b = (float)atof(v.substr(c + 1).c_str());
}

// Path="M534.3,0L534.3,0 0,0" → 起点 (534,0)，终点 (0,0)
static void path_start_end(const std::string &p, float &sx, float &sy, float &ex, float &ey) {
    std::vector<std::pair<float, float>> pts;
    const char *q = p.c_str();
    while (*q) {
        while (*q && !(isdigit((unsigned char)*q) || *q == '-' || *q == '.')) q++;
        if (!*q) break;
        char *end = nullptr;
        float x = strtof(q, &end);
        if (end == q) break;
        q = end;
        while (*q && !(isdigit((unsigned char)*q) || *q == '-' || *q == '.')) q++;
        if (!*q) break;
        float y = strtof(q, &end);
        if (end == q) break;
        q = end;
        pts.push_back({x, y});
    }
    if (pts.size() >= 1) { sx = pts.front().first; sy = pts.front().second; }
    if (pts.size() >= 2) { ex = pts.back().first; ey = pts.back().second; }
}

// 简单标签扫描：找 Elements 里每个顶层元素的 [start,end)
struct Span { size_t s, e; std::string tag; };

static std::vector<Span> top_level_children(const std::string &s, const char *container) {
    std::vector<Span> out;
    std::string open = std::string("<") + container + ">";
    std::string close = std::string("</") + container + ">";
    size_t p = s.find(open);
    if (p == std::string::npos) return out;
    p += open.size();
    size_t end = s.find(close, p);
    if (end == std::string::npos) end = s.size();

    size_t i = p;
    while (i < end) {
        size_t lt = s.find('<', i);
        if (lt == std::string::npos || lt >= end) break;
        size_t gt = s.find('>', lt);
        if (gt == std::string::npos || gt >= end) break;
        std::string raw = s.substr(lt + 1, gt - lt - 1);
        bool closing = raw.size() && raw[0] == '/';
        bool selfc = raw.size() && raw.back() == '/';
        std::string name = raw;
        if (closing) name = name.substr(1);
        if (selfc) name = name.substr(0, name.size() - 1);
        size_t eq = name.find_first_of(" \t/");
        if (eq != std::string::npos) name = name.substr(0, eq);

        if (name == "Elements") { i = lt + 1; continue; }  // 不该出现
        if (closing || selfc) { i = gt + 1; continue; }

        // 找同名结束标签，按嵌套计数
        size_t scan = gt + 1;
        int depth = 1;
        size_t close_at = std::string::npos;
        while (scan < end && depth > 0) {
            size_t l2 = s.find('<', scan);
            if (l2 == std::string::npos || l2 >= end) break;
            size_t g2 = s.find('>', l2);
            if (g2 == std::string::npos || g2 >= end) break;
            std::string r2 = s.substr(l2 + 1, g2 - l2 - 1);
            if (!r2.empty() && r2[0] == '/') {
                std::string n2 = r2.substr(1);
                size_t e2 = n2.find_first_of(" \t/");
                if (e2 != std::string::npos) n2 = n2.substr(0, n2.size() - e2 + e2);
                if (n2 == name) {
                    depth--;
                    if (depth == 0) { close_at = l2; break; }
                }
            } else if (!r2.empty() && r2.back() != '/') {
                std::string n2 = r2.substr(0, r2.find_first_of(" \t/"));
                if (n2 == name) depth++;
            }
            scan = g2 + 1;
        }
        if (close_at == std::string::npos) { i = gt + 1; continue; }
        out.push_back({lt, close_at, name});
        i = close_at + 1;
    }
    return out;
}

static std::string lower(const std::string &s) {
    std::string r = s;
    for (auto &c : r) c = (char)tolower((unsigned char)c);
    return r;
}

static int trans_of(const std::string &k) {
    std::string t = lower(k);
    if (t.empty()) return TRANS_NONE;
    if (t == "fade") return TRANS_FADE;
    if (t.find("dissolve") != std::string::npos) return TRANS_DISSOLVE;
    if (t.find("left") != std::string::npos) return TRANS_SLIDE_LEFT;
    if (t.find("right") != std::string::npos) return TRANS_SLIDE_RIGHT;
    if (t.find("up") != std::string::npos) return TRANS_SLIDE_UP;
    if (t.find("down") != std::string::npos) return TRANS_SLIDE_DOWN;
    return TRANS_OTHER;
}

// #AARRGGBB → RGBA
static uint32_t brush_of(const std::string &v) {
    if (v.size() != 9 || v[0] != '#') return 0xFFFFFFFFu;
    auto hx = [](const char *p) { return (unsigned)strtoul(std::string(p, 2).c_str(), nullptr, 16); };
    unsigned a = hx(v.c_str() + 1), r = hx(v.c_str() + 3), g = hx(v.c_str() + 5), b = hx(v.c_str() + 7);
    return (a << 24) | (b << 16) | (g << 8) | r;  // Image 里是 RGBA 字节序
}

}  // namespace

bool load_enbx_anim(const char *path, std::vector<PageAnim> &out, std::string &err) {
    out.clear();
    std::vector<std::string> xmls;
    if (!enbx_load_slide_xml(path, xmls, err)) return false;

    int total_keys = 0, known_keys = 0;
    for (auto &x : xmls) {
        PageAnim pg;

        // 转场
        std::string tk = str_of(x, 0, x.size(), "TransitionKey");
        pg.trans = trans_of(tk);

        // 底色
        size_t bg = x.find("<Background>");
        if (bg != std::string::npos) {
            size_t bgEnd = x.find("</Background>", bg);
            std::string brush = str_of(x, bg, bgEnd == std::string::npos ? x.size() : bgEnd, "ColorBrush");
            if (!brush.empty()) pg.bg = brush_of(brush);
        }

        // 元素 + 动画
        std::vector<Span> els = top_level_children(x, "Elements");
        std::vector<std::pair<std::string, int>> anim_ids;  // 动画 id → patch 下标
        std::vector<std::pair<std::string, int>> anim_num;  // 动画 id → Number
        for (auto &el : els) {
            size_t a0 = x.find("<Animations>", el.s);
            if (a0 == std::string::npos || a0 > el.e) continue;
            size_t a1 = x.find("</Animations>", a0);
            if (a1 == std::string::npos || a1 > el.e) continue;

            AnimPatch patch;
            patch.x = num_of(x, el.s, el.e, "X", 0.f);
            patch.y = num_of(x, el.s, el.e, "Y", 0.f);
            patch.w = num_of(x, el.s, el.e, "Width", 0.f);
            patch.h = num_of(x, el.s, el.e, "Height", 0.f);
            if (patch.w <= 0.f || patch.h <= 0.f) continue;  // 没有矩形就没法抠

            size_t p = a0;
            while (true) {
                size_t s0 = x.find("<Animation>", p);
                if (s0 == std::string::npos || s0 > a1) break;
                size_t s1 = x.find("</Animation>", s0);
                if (s1 == std::string::npos) break;
                p = s1 + 1;

                AnimKey k;
                k.type = str_of(x, s0, s1, "Type");
                k.id = str_of(x, s0, s1, "Id");
                k.number = (int)num_of(x, s0, s1, "Number", 0.f);
                std::string trg = str_of(x, s0, s1, "Trigger");
                k.trigger = (trg == "Click") ? 0 : (trg == "Before" ? 1 : (trg == "After" ? 2 : 0));
                k.dur_ms = num_of(x, s0, s1, "Duration", 500000.f) / 1000.f;
                k.delay_ms = num_of(x, s0, s1, "Delay", 0.f) / 1000.f;
                if (k.dur_ms <= 0.f) k.dur_ms = 300.f;
                if (k.dur_ms > 20000.f) k.dur_ms = 20000.f;
                if (!str_of(x, s0, s1, "Start").empty()) k.v0 = num_of(x, s0, s1, "Start", 0.f);
                if (!str_of(x, s0, s1, "End").empty()) k.v1 = num_of(x, s0, s1, "End", 1.f);
                k.orient = str_of(x, s0, s1, "Orientation");
                k.direction = str_of(x, s0, s1, "Direction");

                std::string path_d = str_of(x, s0, s1, "Path");
                if (!path_d.empty()) {
                    float sx = 0, sy = 0, ex = 0, ey = 0;
                    path_start_end(path_d, sx, sy, ex, ey);
                    k.tx = sx - ex;
                    k.ty = sy - ey;
                }
                std::string center = str_of(x, s0, s1, "Center");
                if (!center.empty()) pair_of(center, k.cx, k.cy);
                else { k.cx = patch.x + patch.w * 0.5f; k.cy = patch.y + patch.h * 0.5f; }
                std::string ss = str_of(x, s0, s1, "StartSize");
                if (!ss.empty()) pair_of(ss, k.s0x, k.s0y);
                std::string es = str_of(x, s0, s1, "EndSize");
                if (!es.empty()) pair_of(es, k.s1x, k.s1y);

                std::string t = k.type;
                k.known = (t == "FadeIn" || t == "FadeOut" || t == "TranslateIn" || t == "ScaleIn" ||
                           t == "RotationIn" || t == "RotationFadeIn" || t == "RandomizedLinesInEffect" ||
                           t == "GrowIn" || t == "ZoomIn");
                total_keys++;
                if (k.known) known_keys++;
                if (!k.id.empty()) anim_ids.push_back({k.id, (int)pg.patches.size()});
                if (!k.id.empty()) anim_num.push_back({k.id, k.number});
                patch.keys.push_back(k);
            }
            if (!patch.keys.empty()) pg.patches.push_back(std::move(patch));
        }

        // 顺序：AnimationOrders 优先，缺项用 Number，最后按出现顺序
        std::vector<std::string> orders;
        size_t o0 = x.find("<AnimationOrders>");
        if (o0 != std::string::npos) {
            size_t o1 = x.find("</AnimationOrders>", o0);
            size_t p = o0;
            while (true) {
                size_t s0 = x.find("<Item>", p);
                if (s0 == std::string::npos || (o1 != std::string::npos && s0 > o1)) break;
                size_t s1 = x.find("</Item>", s0);
                if (s1 == std::string::npos) break;
                orders.push_back(x.substr(s0 + 6, s1 - s0 - 6));
                p = s1 + 1;
            }
        }
        for (int i = 0; i < (int)pg.patches.size(); i++) {
            auto &pt = pg.patches[i];
            int best = 1 << 20;
            for (auto &k : pt.keys) {
                for (int oi = 0; oi < (int)orders.size(); oi++) {
                    if (orders[oi] == k.id && oi < best) best = oi;
                }
                if (best == (1 << 20) && k.number > 0) best = 1000 + k.number;
            }
            pt.order = (best == (1 << 20)) ? 5000 + i : best;
        }
        std::stable_sort(pg.patches.begin(), pg.patches.end(),
                         [](const AnimPatch &a, const AnimPatch &b) { return a.order < b.order; });

        out.push_back(std::move(pg));
    }
    fprintf(stderr, "[enbx] 动画：%d 页，动画 %d 条（可演 %d 条）\n", (int)out.size(), total_keys, known_keys);
    return true;
}

}  // namespace hht
