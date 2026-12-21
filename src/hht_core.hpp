// hht_core.hpp —— 鸿合 HiteBoard Pro .hht 白板文档解析与渲染核心（不依赖 libobs）
//
// .hht = 标准 ZIP + ZipCrypto 真加密（HiteBoard Pro 3.0.2 内置固定口令）
//        内含 1 个 .xml（页面骨架）+ 1 个 .cnd（命令流）+ N 个 .bmp（素材）
//
// 提供:
//   hht::load()        —— 解包 + 解析成内存结构
//   hht::render_page() —— 把某一页合成为 RGBA8 位图
//
// 供 OBS 插件与独立 CLI 共用。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace hht {

// 默认口令（HiteBoard Pro 3.0.2 内置常量，非用户自设）
extern const char *kDefaultPassword;

struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;  // RGBA8，非预乘
    bool ok() const { return w > 0 && h > 0 && rgba.size() == (size_t)w * h * 4; }
    void fill(int width, int height, uint8_t r, uint8_t g, uint8_t b, uint8_t a);
};

// 仿射矩阵 [sx, 0, 0, sy, tx, ty]
struct Mat {
    float sx = 1, sy = 1, tx = 0, ty = 0;
};

struct ImgElem {
    Image img;
    Mat m;              // OnlyItemTransformMatrix
    float bound[4] = {0, 0, 0, 0};  // x0,y0,x1,y1
    std::string file;   // MultiMediaFile
    int z = 0;
};

struct TxtElem {
    std::string text;   // TextContent（UTF-8）
    Mat m;              // WPFMATRIX
    float boxW = 400, boxH = 100;
    float fontUnit = 100;  // ISWPFTEXTBOX
    int z = 0;
};

struct StrokeElem {
    std::vector<float> pts;    // 已还原成绝对点序列（内容坐标）
    std::vector<float> times;  // 与 pts 对应的绝对时刻（毫秒），取自 <Time Value>
    float width = 8;
    int brushType = 0;
    std::string tex;    // FillTexture
    uint32_t color = 0xFF000000;  // RenderProperty@Color（若有）
    Mat m;
};

// 镜头关键帧（来自 .cnd 的 Slide_Translate / Slide_Translate_And_Scale）
struct CamKey {
    float t = 0;        // 绝对时刻（毫秒，已与 <Time> 对齐）
    float O = 0, P = 0; // 视图中心（页坐标）
    float S = 1;        // 缩放
};

struct Page {
    std::string netID;  // Slide NetID，用于和 .cnd 里的命令关联
    std::vector<CamKey> cams;  // 该页的镜头时间线
    Mat transform;      // Slide@Transform
    float sourceRect[4] = {0, 0, 0, 0};
    std::vector<ImgElem> images;
    std::vector<TxtElem> texts;
    std::vector<StrokeElem> strokes;
};

struct Doc {
    float screenW = 2560, screenH = 1600;
    int hhtVersion = 6;
    std::vector<Page> pages;
    std::vector<std::pair<std::string, Image>> textures;  // 笔刷纹理（TE02.bmp 等）
    std::string xmlName, cndName;

    const Image *texture(const std::string &name) const;
};

enum RenderMode { MODE_AUTO = 0, MODE_VIEW = 1, MODE_FIT = 2 };

// 解包 + 解析。password 为 nullptr 时用默认口令。
bool load(const char *path, const char *password, Doc &out, std::string &err);

// 把第 pageIndex 页（从 0 开始）渲染为 outW×outH 的 RGBA8。
// fontPath 为 nullptr 时自动在常见路径里找中文字体；找不到则跳过文字层。
// timeMs >= 0 时按笔迹时间轴截断：只画到该时刻为止已经写出来的部分（略大于等于则整条画完）。
bool render_page(const Doc &doc, int pageIndex, int outW, int outH, int mode,
                 const char *fontPath, Image &out, std::string &err, float timeMs = -1.f,
                 const Mat *viewOverride = nullptr);

// 用「镜头中心 (O,P) + 缩放 S」构造视图矩阵（.cnd 里 Slide_Translate_And_Scale 的语义）
Mat view_from_camera(float O, float P, float S, float screenW, float screenH);

// 该页笔迹时间轴的总时长（毫秒）；没有笔迹返回 0
float page_duration_ms(const Doc &doc, int pageIndex);

// ─────────── 全局回放时间轴（笔迹与运镜共用一条轴） ───────────
// 每一笔在紧凑时间轴上的位置：真实起点 r0/r1，紧凑起点 c0/c1
struct StrokeSpan {
    int page = -1, idx = -1;
    double r0 = 0, r1 = 0;   // 真实时间（ms，来自 <Time Value>）
    double c0 = 0, c1 = 0;   // 紧凑时间（ms）
};

struct Timeline {
    std::vector<StrokeSpan> spans;   // 按 r0 升序
    double duration = 0;             // 紧凑时间轴总长（ms）
    double realEnd = 0;              // 最后一笔的真实结束时刻
    const StrokeSpan *find(int page, int idx) const {
        for (auto &s : spans) if (s.page == page && s.idx == idx) return &s;
        return nullptr;
    }
};

// gapMs：笔与笔之间停顿压缩后的封顶值；tailMs：最后一笔结束后留给镜头讲解的时间
Timeline build_timeline(const Doc &doc, float gapMs = 260.f, float tailMs = 15000.f);

// 紧凑时间 ↔ 真实时间的互查
double real_from_compact(const Timeline &tl, double tc);

// 按全局时间轴渲染一帧（笔迹逐笔显现 + 镜头推拉）
bool render_frame(const Doc &doc, const Timeline &tl, float compactMs, int outW, int outH,
                  const char *fontPath, Image &out, std::string &err);

// 某一时刻的视口：看哪一页 + 视口中心(页内坐标) + 缩放
struct FrameView {
    int page = 0;
    float ox = 0, oy = 0, s = 1.f;
};

FrameView frame_view(const Doc &doc, const Timeline &tl, float compactMs);

// 只画笔迹层（背景透明），用于插件里「底图缓存 + 笔迹每帧重绘」的分层合成
bool render_ink(const Doc &doc, const Timeline &tl, float compactMs, int outW, int outH,
                Image &out, std::string &err);

// 把某一页按「页内坐标 1:1」渲染成底图（构图模式无关，供插件做纹理缓存）
bool render_page_flat(const Doc &doc, int pageIndex, int outW, int outH,
                      const char *fontPath, Image &out, std::string &err);

// 笔迹是否用笔刷纹理调制透明度（默认 false = 纯色半透明笔，观感更接近真机）
void set_texture_strokes(bool on);

// 把一行文字渲染成紧贴字形边界的白色 RGBA（alpha=字形覆盖率），供插件在控制条上画
// 时间码、页码这类小字。字号以像素计；找不到字体返回 false。
bool render_ui_text(const std::string &utf8, int fontSize, const char *fontPath, Image &out);

// 工具：查系统常见中文字体路径，找不到返回空串
std::string find_cjk_font();

// 工具：写 PNG（用于 CLI / 调试），成功返回 true
bool write_png(const char *path, const Image &img, std::string &err);

// .enbx（希沃白板5 课件）：本质是明文 ZIP，每页自带整页渲染图
//   SlideThumbnails/Slide_N.png —— 抽出来就是 100% 还原的帧
// 所以不需要 soffice，也不需要自己排版。
bool load_enbx_pages(const char *path, std::vector<Image> &pages, int &w, int &h, std::string &err);

// .enbx 页内媒体：希沃把音视频当"元素"放在页里，资源实体在 Resources/ 下，
// 由 Reference.xml 建立 id → 文件名映射。插件要真播，必须把资源抽到磁盘再交给 ffmpeg。
struct EnbxMediaItem {
    int page = 0;       // 0-based，与 load_enbx_pages 输出顺序一致
    bool video = false; // true=Video 元素，false=Audio 元素
    std::string res;    // 包内路径，如 Resources/xxx.mp4
    std::string local;  // 抽到磁盘后的绝对路径
    float x = 0, y = 0, w = 0, h = 0;
    float clip_ms = 0;  // ClipStart（毫秒）
    float volume = 1.0f;
    bool autoplay = false;
    bool loop = false;
};

// 解析页内媒体并抽取资源到 cache_root（已存在且大小一致则跳过）。
// cache_root 传空则用 $HOME/.cache/obs-hht。
bool load_enbx_media(const char *path, const char *cache_root, std::vector<EnbxMediaItem> &out,
                     std::string &err);

// 抽出 .enbx 里所有 Slides/Slide_N.xml 的文本，按页号（与整页图同一顺序）返回。
// 转场（TransitionKey）与对象动画（Animations/AnimationOrders）都在这些 XML 里。
bool enbx_load_slide_xml(const char *path, std::vector<std::string> &xmls, std::string &err);

}  // namespace hht
