// hht_core.cpp —— .hht 解析与渲染核心实现
#include "hht_core.hpp"
#include "png_decode.hpp"

#ifdef _WIN32
#include <direct.h>
#endif
#include <zlib.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <regex>
#include <sstream>

#include <sys/stat.h>

#ifdef HHT_HAVE_FREETYPE
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_GLYPH_H
#endif

namespace hht {

const char *kDefaultPassword = "7u9a0z1h5a1g9yn1n";

// ───────────────────────────── 小工具 ─────────────────────────────

static void logmsg(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

static uint32_t crc_tab[256];
static bool crc_ready = false;
static void crc_init() {
    if (crc_ready) return;
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        crc_tab[i] = c;
    }
    crc_ready = true;
}
static inline uint32_t crc_byte(uint32_t k, uint8_t c) {
    return crc_tab[(k ^ c) & 0xff] ^ (k >> 8);
}

static inline uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

// ───────────────────────────── ZipCrypto ─────────────────────────────
// 关键点：更新密钥状态机必须用「明文」字节，而不是密钥流字节。
// 之前所有 Python 版一度用错这一点，导致字典全量假阴性。

struct ZipKeys {
    uint32_t k0 = 0x12345678, k1 = 0x23456789, k2 = 0x34567890;
    void init(const char *pw) {
        k0 = 0x12345678; k1 = 0x23456789; k2 = 0x34567890;
        for (const unsigned char *p = (const unsigned char *)pw; *p; p++) update(*p);
    }
    inline void update(uint8_t c) {
        k0 = crc_byte(k0, c);
        k1 = (k1 + (k0 & 0xff)) * 134775813u + 1u;
        k2 = crc_byte(k2, (uint8_t)(k1 >> 24));
    }
    inline uint8_t stream() const {
        uint32_t t = (k2 | 2u) & 0xffffu;
        return (uint8_t)((t * (t ^ 1u)) >> 8);
    }
    inline uint8_t decrypt(uint8_t c) {
        uint8_t p = (uint8_t)(c ^ stream());
        update(p);  // ← 用明文更新
        return p;
    }
};

// ───────────────────────────── ZIP 读取 ─────────────────────────────

struct ZipEntry {
    std::string name;
    uint16_t flags = 0, method = 0, dosTime = 0;
    uint32_t crc = 0, csize = 0, usize = 0, lho = 0;
    int index = 0;
};

static bool read_file(const char *path, std::vector<uint8_t> &buf, std::string &err) {
    FILE *f = fopen(path, "rb");
    if (!f) { err = "无法打开文件"; return false; }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); err = "文件为空"; return false; }
    buf.resize((size_t)sz);
    size_t got = fread(buf.data(), 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) { err = "读取不完整"; return false; }
    return true;
}

// 解析中央目录（比本地头可靠：bit3 时本地头里 crc/csize 为 0）
static bool parse_central(const std::vector<uint8_t> &z, std::vector<ZipEntry> &out, std::string &err) {
    if (z.size() < 22) { err = "不是 ZIP"; return false; }
    // 从尾部找 EOCD
    size_t eocd = std::string::npos;
    size_t lim = z.size() > 66000 ? z.size() - 66000 : 0;
    for (size_t i = z.size() - 22 + 1; i-- > lim;) {
        if (rd32(&z[i]) == 0x06054b50u) { eocd = i; break; }
    }
    if (eocd == std::string::npos) { err = "找不到 ZIP 目录尾"; return false; }
    uint16_t count = rd16(&z[eocd + 10]);
    uint32_t cdOff = rd32(&z[eocd + 16]);
    if (cdOff >= z.size()) { err = "ZIP 目录偏移非法"; return false; }

    size_t p = cdOff;
    for (uint16_t i = 0; i < count; i++) {
        if (p + 46 > z.size() || rd32(&z[p]) != 0x02014b50u) { err = "ZIP 目录项损坏"; return false; }
        ZipEntry e;
        e.index = i;
        e.flags = rd16(&z[p + 8]);
        e.method = rd16(&z[p + 10]);
        e.dosTime = rd16(&z[p + 12]);
        e.crc = rd32(&z[p + 16]);
        e.csize = rd32(&z[p + 20]);
        e.usize = rd32(&z[p + 24]);
        uint16_t nlen = rd16(&z[p + 28]), elen = rd16(&z[p + 30]), clen = rd16(&z[p + 32]);
        e.lho = rd32(&z[p + 42]);
        if (p + 46 + nlen > z.size()) { err = "ZIP 名称越界"; return false; }
        e.name.assign((const char *)&z[p + 46], nlen);
        out.push_back(e);
        p += 46 + nlen + elen + clen;
    }
    return true;
}

// 取一个条目的解压后内容
static bool extract(const std::vector<uint8_t> &z, const ZipEntry &e, const char *pw,
                    std::vector<uint8_t> &out, std::string &err) {
    if (e.lho + 30 > z.size() || rd32(&z[e.lho]) != 0x04034b50u) { err = "本地头损坏: " + e.name; return false; }
    uint16_t nlen = rd16(&z[e.lho + 26]), elen = rd16(&z[e.lho + 28]);
    size_t data = (size_t)e.lho + 30 + nlen + elen;
    if (data + e.csize > z.size()) { err = "数据越界: " + e.name; return false; }

    bool enc = (e.flags & 1) != 0;
    std::vector<uint8_t> raw;
    if (enc) {
        if (e.csize < 13) { err = "密文过短: " + e.name; return false; }
        const uint8_t *src = &z[data];
        ZipKeys keys;
        keys.init(pw);
        // 12 字节加密头
        uint8_t hdr[12];
        for (int i = 0; i < 12; i++) hdr[i] = keys.decrypt(src[i]);
        // 校验字节：优先 (dosTime>>8)&0xFF，兼容 (crc>>24)&0xFF
        uint8_t chk1 = (uint8_t)((e.dosTime >> 8) & 0xff);
        uint8_t chk2 = (uint8_t)((e.crc >> 24) & 0xff);
        if (hdr[11] != chk1 && hdr[11] != chk2) { err = "口令校验失败: " + e.name; return false; }
        raw.resize(e.csize - 12);
        for (size_t i = 0; i < raw.size(); i++) raw[i] = keys.decrypt(src[12 + i]);
    } else {
        raw.assign(&z[data], &z[data] + e.csize);
    }

    if (e.method == 0) {
        out.swap(raw);
        return true;
    }
    if (e.method != 8) { err = "不支持的压缩方式"; return false; }

    out.resize(e.usize ? e.usize : 1);
    z_stream s{};
    if (inflateInit2(&s, -MAX_WBITS) != Z_OK) { err = "inflate 初始化失败"; return false; }
    s.next_in = raw.data();
    s.avail_in = (uInt)raw.size();
    s.next_out = out.data();
    s.avail_out = (uInt)out.size();
    int r = inflate(&s, Z_FINISH);
    inflateEnd(&s);
    if (r != Z_STREAM_END && r != Z_OK) { err = "解压失败: " + e.name; return false; }
    out.resize(s.total_out);
    return true;
}

// ───────────────────────────── BMP 解码 ─────────────────────────────
// 支持 8/24/32bpp，BI_RGB 与 BI_BITFIELDS（32bpp 常见）

static bool decode_bmp(const std::vector<uint8_t> &b, Image &img) {
    if (b.size() < 54 || b[0] != 'B' || b[1] != 'M') return false;
    uint32_t off = rd32(&b[10]);
    uint32_t hsz = rd32(&b[14]);
    int32_t w = (int32_t)rd32(&b[18]);
    int32_t h = (int32_t)rd32(&b[22]);
    uint16_t planes = rd16(&b[26]);
    uint16_t bpp = rd16(&b[28]);
    uint32_t comp = rd32(&b[30]);
    (void)planes;
    if (w <= 0 || h == 0) return false;
    bool topdown = h < 0;
    int H = h < 0 ? -h : h;
    if (bpp != 8 && bpp != 24 && bpp != 32) return false;
    if (comp != 0 && comp != 3) return false;
    if (w > 20000 || H > 20000) return false;

    img.fill(w, H, 255, 255, 255, 255);

    // 调色板（8bpp）
    std::vector<uint8_t> pal;
    if (bpp == 8) {
        uint32_t used = rd32(&b[46]);
        if (!used) used = 256;
        size_t pstart = 14 + hsz;
        if (pstart + used * 4 > b.size()) return false;
        pal.resize(used * 4);
        memcpy(pal.data(), &b[pstart], used * 4);
    }

    // 32bpp BI_BITFIELDS 掩码（部分导出器会写）
    uint32_t rmask = 0xff0000, gmask = 0x00ff00, bmask = 0x0000ff, amask = 0;
    if (bpp == 32 && comp == 3 && 14 + 40 + 12 <= b.size()) {
        rmask = rd32(&b[54]); gmask = rd32(&b[58]); bmask = rd32(&b[62]);
        if (14 + hsz >= 56 && hsz >= 56) amask = rd32(&b[66]);
    }

    auto mask_shift = [](uint32_t m) -> int { int s = 0; while (m && !(m & 1)) { m >>= 1; s++; } return s; };
    auto mask_max = [&](uint32_t m) -> uint32_t { int s = mask_shift(m); m >>= s; return m ? m : 1; };
    int rs = mask_shift(rmask), gs = mask_shift(gmask), bs = mask_shift(bmask), as = mask_shift(amask);
    uint32_t rmx = mask_max(rmask), gmx = mask_max(gmask), bmx = mask_max(bmask), amx = mask_max(amask);

    size_t stride = ((size_t)w * bpp / 8 + 3) & ~(size_t)3;
    if (off + stride * H > b.size()) return false;

    for (int y = 0; y < H; y++) {
        int sy = topdown ? y : (H - 1 - y);
        const uint8_t *row = &b[off + stride * sy];
        uint8_t *dst = &img.rgba[(size_t)y * w * 4];
        for (int x = 0; x < w; x++, dst += 4) {
            uint8_t r, g, bl, a = 255;
            if (bpp == 8) {
                uint8_t i = row[x];
                if ((size_t)i * 4 + 3 < pal.size()) {
                    bl = pal[i * 4]; g = pal[i * 4 + 1]; r = pal[i * 4 + 2];
                } else { r = g = bl = i; }
            } else if (bpp == 24) {
                const uint8_t *p = row + x * 3;
                bl = p[0]; g = p[1]; r = p[2];
            } else {
                uint32_t v = rd32(row + x * 4);
                r = (uint8_t)(((v & rmask) >> rs) * 255u / rmx);
                g = (uint8_t)(((v & gmask) >> gs) * 255u / gmx);
                bl = (uint8_t)(((v & bmask) >> bs) * 255u / bmx);
                if (amask) a = (uint8_t)(((v & amask) >> as) * 255u / amx);
            }
            dst[0] = r; dst[1] = g; dst[2] = bl; dst[3] = a;
        }
    }
    return true;
}

// ───────────────────────────── 属性/数值解析 ─────────────────────────────

static std::map<std::string, std::string> attrs(const std::string &s) {
    std::map<std::string, std::string> m;
    static const std::regex re(R"re(([\w:]+)\s*=\s*"([^"]*)")re");
    for (std::sregex_iterator it(s.begin(), s.end(), re), e; it != e; ++it)
        m[(*it)[1].str()] = (*it)[2].str();
    return m;
}

static std::vector<float> numlist(const std::string &s) {
    std::vector<float> v;
    const char *p = s.c_str();
    while (*p) {
        while (*p && !(isdigit((unsigned char)*p) || *p == '-' || *p == '+' || *p == '.')) p++;
        if (!*p) break;
        char *end = nullptr;
        double d = strtod(p, &end);
        if (end == p) { p++; continue; }
        v.push_back((float)d);
        p = end;
    }
    return v;
}

static Mat to_mat(const std::string &s) {
    Mat m;
    auto v = numlist(s);
    if (v.size() >= 6) { m.sx = v[0]; m.sy = v[3]; m.tx = v[4]; m.ty = v[5]; }
    return m;
}

static void to_bound(const std::string &s, float out[4]) {
    auto v = numlist(s);
    if (v.size() >= 8) {
        float x0 = v[0], x1 = v[0], y0 = v[1], y1 = v[1];
        for (size_t i = 2; i + 1 < v.size(); i += 2) {
            x0 = std::min(x0, v[i]); x1 = std::max(x1, v[i]);
            y0 = std::min(y0, v[i + 1]); y1 = std::max(y1, v[i + 1]);
        }
        out[0] = x0; out[1] = y0; out[2] = x1; out[3] = y1;
    } else if (v.size() >= 4) {
        out[0] = v[0]; out[1] = v[1]; out[2] = v[2]; out[3] = v[3];
    }
}

// ───────────────────────────── Doc::texture ─────────────────────────────

const Image *Doc::texture(const std::string &name) const {
    for (auto &t : textures)
        if (t.first == name) return &t.second;
    return nullptr;
}

// ───────────────────────────── load() ─────────────────────────────

static bool ends_with(const std::string &s, const char *suf) {
    size_t n = strlen(suf);
    return s.size() >= n && s.compare(s.size() - n, n, suf) == 0;
}

bool load(const char *path, const char *password, Doc &out, std::string &err) {
    crc_init();
    std::vector<uint8_t> z;
    if (!read_file(path, z, err)) return false;

    std::vector<ZipEntry> entries;
    if (!parse_central(z, entries, err)) return false;

    const char *pw = (password && *password) ? password : kDefaultPassword;

    // 第一遍：分类
    int xmlIdx = -1, cndIdx = -1;
    std::vector<int> bmpIdx;
    for (size_t i = 0; i < entries.size(); i++) {
        const auto &e = entries[i];
        if (ends_with(e.name, ".xml")) xmlIdx = (int)i;
        else if (ends_with(e.name, ".cnd")) cndIdx = (int)i;
        else if (ends_with(e.name, ".bmp")) bmpIdx.push_back((int)i);
    }
    if (xmlIdx < 0) { err = "压缩包里没有 .xml"; return false; }
    out.xmlName = entries[xmlIdx].name;
    if (cndIdx >= 0) out.cndName = entries[cndIdx].name;

    // 解 xml
    std::vector<uint8_t> xmlbuf;
    if (!extract(z, entries[xmlIdx], pw, xmlbuf, err)) return false;

    // 解 bmp（含笔刷纹理）
    for (int i : bmpIdx) {
        std::vector<uint8_t> b;
        std::string e2;
        if (!extract(z, entries[i], pw, b, e2)) { logmsg("[hht] 跳过 %s: %s", entries[i].name.c_str(), e2.c_str()); continue; }
        Image im;
        if (!decode_bmp(b, im)) { logmsg("[hht] BMP 解码失败: %s", entries[i].name.c_str()); continue; }
        out.textures.emplace_back(entries[i].name, std::move(im));
    }
    if (out.textures.empty()) { err = "没有任何可用图片"; return false; }

    std::string xml((const char *)xmlbuf.data(), xmlbuf.size());

    // 屏幕尺寸
    {
        std::smatch m;
        static const std::regex re(R"re(CXscreen\s*=\s*"([\d.]+)"[^>]*CYscreen\s*=\s*"([\d.]+)")re");
        if (std::regex_search(xml, m, re)) { out.screenW = (float)atof(m[1].str().c_str()); out.screenH = (float)atof(m[2].str().c_str()); }
        static const std::regex rev(R"re(HHT-Version\s*=\s*"(\d+)")re");
        if (std::regex_search(xml, m, rev)) out.hhtVersion = atoi(m[1].str().c_str());
    }

    // 遍历 Slide
    static const std::regex reSlide(R"(<Slide\b([^>]*)>([\s\S]*?)</Slide>)");
    for (std::sregex_iterator it(xml.begin(), xml.end(), reSlide), e; it != e; ++it) {
        Page pg;
        auto sa = attrs((*it)[1].str());
        if (sa.count("NetID")) pg.netID = sa["NetID"];
        pg.transform = to_mat(sa.count("Transform") ? sa["Transform"] : "1,0,0,1,0,0");
        if (sa.count("SlideSourceRect")) {
            auto v = numlist(sa["SlideSourceRect"]);
            for (int i = 0; i < 4 && i < (int)v.size(); i++) pg.sourceRect[i] = v[i];
        }
        std::string body = (*it)[2].str();

        // 图片
        static const std::regex reImg(R"(<HHImagePic\s([^>]*)>)");
        for (std::sregex_iterator jt(body.begin(), body.end(), reImg), je; jt != je; ++jt) {
            auto a = attrs((*jt)[1].str());
            std::string fn = a.count("MultiMediaFile") ? a["MultiMediaFile"] : "";
            while (!fn.empty() && fn.back() == '|') fn.pop_back();
            const Image *src = out.texture(fn);
            if (!src) continue;
            ImgElem el;
            el.img = *src;
            el.file = fn;
            el.m = to_mat(a.count("OnlyItemTransformMatrix") ? a["OnlyItemTransformMatrix"] : "1,0,0,1,0,0");
            if (a.count("Bound")) to_bound(a["Bound"], el.bound);
            el.z = a.count("ZOrder") ? atoi(a["ZOrder"].c_str()) : 0;
            pg.images.push_back(std::move(el));
        }

        // 文字
        static const std::regex reTxt(R"(<HHTextBoard\s([^>]*)>)");
        for (std::sregex_iterator jt(body.begin(), body.end(), reTxt), je; jt != je; ++jt) {
            auto a = attrs((*jt)[1].str());
            if (!a.count("TextContent") || a["TextContent"].empty()) continue;
            TxtElem el;
            el.text = a["TextContent"];
            el.m = to_mat(a.count("WPFMATRIX") ? a["WPFMATRIX"] : "1,0,0,1,0,0");
            el.boxW = a.count("WPFTEXTBOXWIDE") ? (float)atof(a["WPFTEXTBOXWIDE"].c_str()) : 400.f;
            el.boxH = a.count("WPFTEXTBOXHEIGHT") ? (float)atof(a["WPFTEXTBOXHEIGHT"].c_str()) : 100.f;
            el.fontUnit = a.count("ISWPFTEXTBOX") ? (float)atof(a["ISWPFTEXTBOX"].c_str()) : 100.f;
            el.z = a.count("ZOrder") ? atoi(a["ZOrder"].c_str()) : 0;
            pg.texts.push_back(std::move(el));
        }

        // 笔迹
        static const std::regex reStroke(R"(<HHSmoothStroke\s([^>]*)>([\s\S]*?)</HHSmoothStroke>)");
        for (std::sregex_iterator jt(body.begin(), body.end(), reStroke), je; jt != je; ++jt) {
            auto a = attrs((*jt)[1].str());
            std::string sb = (*jt)[2].str();
            std::smatch m;
            StrokeElem el;
            static const std::regex reRP(R"(<RenderProperty\s([^>]*)/?>)");
            if (std::regex_search(sb, m, reRP)) {
                auto ra = attrs(m[1].str());
                if (ra.count("Width")) el.width = (float)atof(ra["Width"].c_str());
                if (ra.count("BrushType")) el.brushType = atoi(ra["BrushType"].c_str());
                if (ra.count("FillTexture")) el.tex = ra["FillTexture"];
                if (ra.count("Color")) el.color = (uint32_t)strtoul(ra["Color"].c_str(), nullptr, 10);
            }
            static const std::regex reXY(R"re(<XY\s+Value\s*=\s*"([^"]*)")re");
            if (!std::regex_search(sb, m, reXY)) continue;
            auto v = numlist(m[1].str());
            if (v.size() < 4) continue;
            // 首个是起点，之后是 dx,dy 增量对
            float cx = v[0], cy = v[1];
            el.pts.push_back(cx); el.pts.push_back(cy);
            for (size_t k = 2; k + 1 < v.size(); k += 2) {
                cx += v[k]; cy += v[k + 1];
                el.pts.push_back(cx); el.pts.push_back(cy);
            }
            el.m = to_mat(a.count("OnlyItemTransformMatrix") ? a["OnlyItemTransformMatrix"] : "1,0,0,1,0,0");

            // <Time Value="起始毫秒,增量,增量,..."/> —— 与 pts 一一对应
            static const std::regex reTime(R"re(<Time\s+Value\s*=\s*"([^"]*)")re");
            if (std::regex_search(sb, m, reTime)) {
                auto tv = numlist(m[1].str());
                if (!tv.empty()) {
                    float acc = tv[0];
                    el.times.push_back(acc);
                    for (size_t k = 1; k < tv.size() && el.times.size() < el.pts.size() / 2; k++) {
                        acc += tv[k];
                        el.times.push_back(acc);
                    }
                }
            }
            pg.strokes.push_back(std::move(el));
        }

        out.pages.push_back(std::move(pg));
    }

    if (out.pages.empty()) { err = "XML 里没有 Slide"; return false; }

    // ── 解析 .cnd 的镜头时间线（同样是 XML，只是根元素不同）──
    if (cndIdx >= 0) {
        std::vector<uint8_t> cb;
        std::string e2;
        if (extract(z, entries[cndIdx], pw, cb, e2)) {
            std::string cs((const char *)cb.data(), cb.size());
            struct Raw {
                float t;
                std::string slide;
                float O = 0, P = 0, S = 0;
                bool hasOP = false, hasS = false;
            };
            std::vector<Raw> raws;
            // cnd 是几十 KB 的单行文本，std::regex 会因回溯耗尽栈（已实测栈溢出），
            // 这里必须手写扫描。
            size_t pos = 0;
            while (true) {
                size_t b = cs.find("<Command ", pos);
                if (b == std::string::npos) break;
                size_t e = cs.find("/>", b);
                if (e == std::string::npos) break;
                std::string cmdText = cs.substr(b + 9, e - b - 9);
                pos = e + 2;
                auto a = attrs(cmdText);
                auto nm = a.find("Name");
                if (nm == a.end()) continue;
                if (nm->second != "Slide_Translate" && nm->second != "Slide_Translate_And_Scale") continue;
                Raw r;
                if (a.count("StartTime")) r.t = (float)(atof(a["StartTime"].c_str()) / 1e6);  // cnd 用 ns，转 ms
                auto idIt = a.find("IDs");
                if (idIt != a.end()) {
                    std::string ids = idIt->second;
                    size_t comma = ids.find(',');
                    r.slide = comma == std::string::npos ? ids : ids.substr(0, comma);
                }
                if (a.count("O") && a.count("P")) {
                    r.O = (float)atof(a["O"].c_str());
                    r.P = (float)atof(a["P"].c_str());
                    r.hasOP = true;
                }
                if (a.count("S")) { r.S = (float)atof(a["S"].c_str()); r.hasS = true; }
                if (r.slide.empty()) continue;
                raws.push_back(r);
            }
            std::sort(raws.begin(), raws.end(), [](const Raw &x, const Raw &y) { return x.t < y.t; });

            std::map<std::string, int> slideIdx;
            for (size_t i = 0; i < out.pages.size(); i++)
                if (!out.pages[i].netID.empty()) slideIdx[out.pages[i].netID] = (int)i;

            float lastS = out.pages.front().transform.sx;
            float lastO = 0, lastP = 0;
            for (auto &r : raws) {
                if (r.hasS) lastS = r.S;
                if (r.hasOP) { lastO = r.O; lastP = r.P; }
                auto si = slideIdx.find(r.slide);
                if (si == slideIdx.end()) continue;
                CamKey k;
                k.t = r.t;
                k.O = lastO; k.P = lastP; k.S = lastS;
                out.pages[si->second].cams.push_back(k);
            }
            logmsg("[hht] 镜头关键帧: %zu 条", (size_t)raws.size());
        }
    }
    return true;
}

// ───────────────────────────── 绘图原语 ─────────────────────────────

void Image::fill(int width, int height, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    w = width; h = height;
    rgba.assign((size_t)w * h * 4, 0);
    for (size_t i = 0; i < (size_t)w * h; i++) {
        rgba[i * 4] = r; rgba[i * 4 + 1] = g; rgba[i * 4 + 2] = b; rgba[i * 4 + 3] = a;
    }
}

// 源 RGBA 覆盖到目标（带 alpha 混合，非预乘）；scale 时用双线性采样
static void blit(Image &dst, const Image &src, int x0, int y0, int tw, int th, bool scale) {
    if (tw <= 0 || th <= 0) return;
    const float sxr = (float)src.w / tw, syr = (float)src.h / th;
    for (int y = 0; y < th; y++) {
        int dy = y0 + y;
        if (dy < 0 || dy >= dst.h) continue;
        for (int x = 0; x < tw; x++) {
            int dx = x0 + x;
            if (dx < 0 || dx >= dst.w) continue;
            uint8_t s[4];
            if (scale) {
                float fx = (x + 0.5f) * sxr - 0.5f, fy = (y + 0.5f) * syr - 0.5f;
                int ix = (int)floorf(fx), iy = (int)floorf(fy);
                float ax = fx - ix, ay = fy - iy;
                int ix1 = std::min(ix + 1, src.w - 1), iy1 = std::min(iy + 1, src.h - 1);
                ix = std::max(0, std::min(ix, src.w - 1));
                iy = std::max(0, std::min(iy, src.h - 1));
                const uint8_t *p00 = &src.rgba[((size_t)iy * src.w + ix) * 4];
                const uint8_t *p10 = &src.rgba[((size_t)iy * src.w + ix1) * 4];
                const uint8_t *p01 = &src.rgba[((size_t)iy1 * src.w + ix) * 4];
                const uint8_t *p11 = &src.rgba[((size_t)iy1 * src.w + ix1) * 4];
                for (int c = 0; c < 4; c++) {
                    float top = p00[c] * (1 - ax) + p10[c] * ax;
                    float bot = p01[c] * (1 - ax) + p11[c] * ax;
                    s[c] = (uint8_t)(top * (1 - ay) + bot * ay);
                }
            } else {
                if (x >= src.w || y >= src.h) continue;
                const uint8_t *p = &src.rgba[((size_t)y * src.w + x) * 4];
                s[0] = p[0]; s[1] = p[1]; s[2] = p[2]; s[3] = p[3];
            }
            uint8_t *d = &dst.rgba[((size_t)dy * dst.w + dx) * 4];
            int a = s[3];
            if (a == 0) continue;
            if (a == 255) { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 255; continue; }
            int ia = 255 - a;
            d[0] = (uint8_t)((s[0] * a + d[0] * ia) / 255);
            d[1] = (uint8_t)((s[1] * a + d[1] * ia) / 255);
            d[2] = (uint8_t)((s[2] * a + d[2] * ia) / 255);
            d[3] = 255;
        }
    }
}

// Chaikin 曲线平滑
static std::vector<std::pair<float, float>> chaikin(const std::vector<std::pair<float, float>> &in, int iters) {
    if (in.size() < 3) return in;
    std::vector<std::pair<float, float>> pts = in;
    for (int k = 0; k < iters; k++) {
        std::vector<std::pair<float, float>> o;
        o.reserve(pts.size() * 2);
        o.push_back(pts.front());
        for (size_t i = 0; i + 1 < pts.size(); i++) {
            auto p = pts[i], q = pts[i + 1];
            o.push_back({0.75f * p.first + 0.25f * q.first, 0.75f * p.second + 0.25f * q.second});
            o.push_back({0.25f * p.first + 0.75f * q.first, 0.25f * p.second + 0.75f * q.second});
        }
        o.push_back(pts.back());
        pts.swap(o);
    }
    return pts;
}

// 把笔刷纹理按 cell 尺寸做 box 平均降采样，得到 cell×cell 的亮度查找表。
// 直接按 cell 平铺索引，避免浮点采样跨纹素产生的摩尔纹（曾导致笔迹变点阵）。
static const std::vector<uint8_t> *tile_lut(const Image *tex, int cell) {
    static std::map<std::pair<const void *, int>, std::vector<uint8_t>> cache;
    auto key = std::make_pair((const void *)tex, cell);
    auto it = cache.find(key);
    if (it != cache.end()) return &it->second;
    std::vector<uint8_t> lut((size_t)cell * cell, 255);
    if (tex && tex->w > 0 && tex->h > 0) {
        for (int ty = 0; ty < cell; ty++) {
            int y0 = ty * tex->h / cell;
            int y1 = std::max(y0 + 1, (ty + 1) * tex->h / cell);
            for (int tx = 0; tx < cell; tx++) {
                int x0 = tx * tex->w / cell;
                int x1 = std::max(x0 + 1, (tx + 1) * tex->w / cell);
                double sum = 0;
                int n = 0;
                for (int y = y0; y < y1 && y < tex->h; y++)
                    for (int x = x0; x < x1 && x < tex->w; x++) {
                        const uint8_t *q = &tex->rgba[((size_t)y * tex->w + x) * 4];
                        sum += (q[0] * 299 + q[1] * 587 + q[2] * 114) / 1000.0;
                        n++;
                    }
                lut[(size_t)ty * cell + tx] = n ? (uint8_t)(sum / n) : 255;
            }
        }
    }
    return &(cache[key] = std::move(lut));
}

static bool g_texture_strokes = false;
void set_texture_strokes(bool on) { g_texture_strokes = on; }

// 半透明笔迹：默认纯色（RGB 105,105,110，α=150），与真机观感一致
// 纹理按 cell 尺寸平铺，相位对齐画布原点（与参考实现一致）
static void draw_stroke_textured(Image &cv, const std::vector<std::pair<float, float>> &ptsIn,
                                 float width, const Image *tex, int alpha) {
    if (ptsIn.size() < 2) return;
    auto pts = chaikin(ptsIn, 2);
    float hw = std::max(1.f, width) * 0.5f;
    float rad = hw;
    int cell = std::max(6, (int)lroundf(std::max(1.f, width) * 1.4f));

    // 包围盒
    float mnx = pts[0].first, mxx = pts[0].first, mny = pts[0].second, mxy = pts[0].second;
    for (auto &p : pts) {
        mnx = std::min(mnx, p.first); mxx = std::max(mxx, p.first);
        mny = std::min(mny, p.second); mxy = std::max(mxy, p.second);
    }
    int x0 = (int)std::floor(mnx - rad - 1), x1 = (int)std::ceil(mxx + rad + 1);
    int y0 = (int)std::floor(mny - rad - 1), y1 = (int)std::ceil(mxy + rad + 1);
    x0 = std::max(0, x0); y0 = std::max(0, y0);
    x1 = std::min(cv.w - 1, x1); y1 = std::min(cv.h - 1, y1);
    if (x1 < x0 || y1 < y0) return;

    const int tw = tex ? tex->w : 0, th = tex ? tex->h : 0;
    const std::vector<uint8_t> *lut = (tex && tw > 0 && th > 0) ? tile_lut(tex, cell) : nullptr;

    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            // 到折线的最近距离
            float best = 1e9f;
            for (size_t i = 0; i + 1 < pts.size(); i++) {
                float ax = pts[i].first, ay = pts[i].second;
                float bx = pts[i + 1].first, by = pts[i + 1].second;
                float vx = bx - ax, vy = by - ay;
                float wx = x + 0.5f - ax, wy = y + 0.5f - ay;
                float len2 = vx * vx + vy * vy;
                float t = len2 > 0 ? (wx * vx + wy * vy) / len2 : 0;
                t = std::max(0.f, std::min(1.f, t));
                float dx = wx - t * vx, dy = wy - t * vy;
                float d = dx * dx + dy * dy;
                if (d < best) best = d;
            }
            // 端点圆头
            for (auto &p : {(size_t)0, pts.size() - 1}) {
                float dx = x + 0.5f - pts[p].first, dy = y + 0.5f - pts[p].second;
                float d = dx * dx + dy * dy;
                if (d < best) best = d;
            }
            float dist = sqrtf(best);
            if (dist > rad) continue;

            // 覆盖率（边缘 1px 抗锯齿）
            float cov = std::min(1.f, rad - dist + 0.5f);
            if (cov <= 0) continue;

            int a;
            uint8_t r = 105, g = 105, b = 110;
            if (g_texture_strokes && lut) {
                // 纹理调制模式：用笔刷纹理亮度轻微调制透明度（低通后，不出现棋盘格）
                int lx = x % cell, ly = y % cell;
                int lum = (*lut)[(size_t)ly * cell + lx];
                a = (int)((0.45f + 0.55f * lum / 255.f) * alpha);
            } else {
                a = alpha;
            }
            a = (int)(a * cov);
            if (a <= 0) continue;

            uint8_t *d = &cv.rgba[((size_t)y * cv.w + x) * 4];
            int ia = 255 - a;
            d[0] = (uint8_t)((r * a + d[0] * ia) / 255);
            d[1] = (uint8_t)((g * a + d[1] * ia) / 255);
            d[2] = (uint8_t)((b * a + d[2] * ia) / 255);
            d[3] = 255;
        }
    }
}

// ───────────────────────────── 文字渲染 ─────────────────────────────

std::string find_cjk_font() {
    const char *cands[] = {
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/opentype/noto/NotoSansCJKsc-Regular.otf",
        "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
        "/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc",
        // Android / Termux（平板真机走的就是这几条）
        "/system/fonts/NotoSansCJK-Regular.ttc",
        "/system/fonts/MiSansVF.ttf",
        "/system/fonts/DroidSansFallback.ttf",
        "/data/data/com.termux/files/usr/share/fonts/TTF/wqy-microhei.ttc",
        "/System/Library/Fonts/PingFang.ttc",
        "C:/Windows/Fonts/msyh.ttc",
        "C:/Windows/Fonts/simhei.ttf",
    };
    for (auto p : cands) {
        FILE *f = fopen(p, "rb");
        if (f) { fclose(f); return p; }
    }
    return std::string();
}

#ifdef HHT_HAVE_FREETYPE
static void utf8_cp(const std::string &s, size_t &i, uint32_t &cp) {
    unsigned char c = (unsigned char)s[i];
    if (c < 0x80) { cp = c; i++; return; }
    int n = 0; uint32_t v = 0;
    if ((c & 0xE0) == 0xC0) { n = 1; v = c & 0x1F; }
    else if ((c & 0xF0) == 0xE0) { n = 2; v = c & 0x0F; }
    else if ((c & 0xF8) == 0xF0) { n = 3; v = c & 0x07; }
    else { cp = 0xFFFD; i++; return; }
    if (i + n >= s.size()) { cp = 0xFFFD; i = s.size(); return; }
    for (int k = 1; k <= n; k++) v = (v << 6) | ((unsigned char)s[i + k] & 0x3F);
    i += n + 1;
    cp = v;
}

static bool draw_text(Image &cv, const std::string &text, int px, int py, int fontSize,
                      const char *fontPath) {
    FT_Library lib;
    if (FT_Init_FreeType(&lib)) return false;
    FT_Face face;
    if (FT_New_Face(lib, fontPath, 0, &face)) { FT_Done_FreeType(lib); return false; }
    FT_Set_Pixel_Sizes(face, 0, (FT_UInt)fontSize);

    int penX = px, penY = py + fontSize;
    size_t i = 0;
    while (i < text.size()) {
        uint32_t cp;
        utf8_cp(text, i, cp);
        if (cp == '\r') continue;
        if (cp == '\n') { penX = px; penY += fontSize + 2; continue; }
        if (FT_Load_Char(face, cp, FT_LOAD_RENDER)) continue;
        FT_GlyphSlot g = face->glyph;
        const FT_Bitmap &bm = g->bitmap;
        int gx = penX + g->bitmap_left, gy = penY - g->bitmap_top;
        for (unsigned int yy = 0; yy < bm.rows; yy++) {
            int dy = gy + (int)yy;
            if (dy < 0 || dy >= cv.h) continue;
            for (unsigned int xx = 0; xx < bm.width; xx++) {
                int dx = gx + (int)xx;
                if (dx < 0 || dx >= cv.w) continue;
                int a = bm.buffer[yy * bm.pitch + xx];
                if (!a) continue;
                uint8_t *d = &cv.rgba[((size_t)dy * cv.w + dx) * 4];
                int ia = 255 - a;
                d[0] = (uint8_t)((0 * a + d[0] * ia) / 255);
                d[1] = (uint8_t)((0 * a + d[1] * ia) / 255);
                d[2] = (uint8_t)((0 * a + d[2] * ia) / 255);
                d[3] = 255;
            }
        }
        penX += (int)(g->advance.x >> 6);
    }
    FT_Done_Face(face);
    FT_Done_FreeType(lib);
    return true;
}
#endif

// ───────────────────── 控制条用的小字渲染（白字 + 紧边界） ─────────────────────
// 直接复用 draw_text 那套 freetype 逻辑，但字色固定白、只写 alpha，
// 并裁掉四周空白，插件拿到就能按"像素尺寸"摆到按钮旁边。
bool render_ui_text(const std::string &utf8, int fontSize, const char *fontPath, Image &out) {
    out = Image();
#ifdef HHT_HAVE_FREETYPE
    if (utf8.empty() || fontSize <= 0 || !fontPath || !*fontPath) return false;
    int W = (int)utf8.size() * fontSize + 16;
    if (W < fontSize * 2) W = fontSize * 2;
    Image tmp;
    tmp.w = W;
    tmp.h = fontSize * 2 + 8;
    tmp.rgba.assign((size_t)tmp.w * tmp.h * 4, 0);

    FT_Library lib;
    if (FT_Init_FreeType(&lib)) return false;
    FT_Face face;
    if (FT_New_Face(lib, fontPath, 0, &face)) { FT_Done_FreeType(lib); return false; }
    FT_Set_Pixel_Sizes(face, 0, (FT_UInt)fontSize);
    int penX = 4, penY = 4 + fontSize;
    size_t i = 0;
    while (i < utf8.size()) {
        uint32_t cp;
        utf8_cp(utf8, i, cp);
        if (FT_Load_Char(face, cp, FT_LOAD_RENDER)) continue;
        FT_GlyphSlot g = face->glyph;
        const FT_Bitmap &bm = g->bitmap;
        int gx = penX + g->bitmap_left, gy = penY - g->bitmap_top;
        for (unsigned int yy = 0; yy < bm.rows; yy++) {
            int dy = gy + (int)yy;
            if (dy < 0 || dy >= tmp.h) continue;
            for (unsigned int xx = 0; xx < bm.width; xx++) {
                int dx = gx + (int)xx;
                if (dx < 0 || dx >= tmp.w) continue;
                int a = bm.buffer[yy * bm.pitch + xx];
                if (!a) continue;
                uint8_t *d = &tmp.rgba[((size_t)dy * tmp.w + dx) * 4];
                d[0] = d[1] = d[2] = 255;
                if ((int)d[3] < a) d[3] = (uint8_t)a;
            }
        }
        penX += (int)(g->advance.x >> 6);
        if (penX > tmp.w - fontSize) break;
    }
    FT_Done_Face(face);
    FT_Done_FreeType(lib);

    int x0 = tmp.w, y0 = tmp.h, x1 = -1, y1 = -1;
    for (int y = 0; y < tmp.h; y++)
        for (int x = 0; x < tmp.w; x++)
            if (tmp.rgba[((size_t)y * tmp.w + x) * 4 + 3]) {
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
                if (y < y0) y0 = y;
                if (y > y1) y1 = y;
            }
    if (x1 < 0) return false;
    out.w = x1 - x0 + 1;
    out.h = y1 - y0 + 1;
    out.rgba.resize((size_t)out.w * out.h * 4);
    for (int y = 0; y < out.h; y++)
        memcpy(&out.rgba[(size_t)y * out.w * 4],
               &tmp.rgba[((size_t)(y + y0) * tmp.w + x0) * 4], (size_t)out.w * 4);
    return true;
#else
    (void)utf8; (void)fontSize; (void)fontPath;
    return false;
#endif
}

// ───────────────────────────── render_page() ─────────────────────────────

struct PlacedImg { int x, y, w, h; };

// 压缩时间轴：保留每条笔迹内部的书写节奏，笔迹之间只留固定停顿。
// 真实时间轴里 99% 是老师讲解时的空白，直接照搬没有观赏性。
static const float kStrokeGapMs = 400.f;

static float compact_layout(const Page &pg, std::vector<float> *outStart) {
    std::vector<int> order;
    for (size_t i = 0; i < pg.strokes.size(); i++) {
        const auto &st = pg.strokes[i];
        if (!st.times.empty() && st.pts.size() >= 4) order.push_back((int)i);
    }
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        return pg.strokes[a].times.front() < pg.strokes[b].times.front();
    });
    if (outStart) outStart->assign(pg.strokes.size(), -1.f);
    float cursor = 0.f;
    for (size_t j = 0; j < order.size(); j++) {
        const auto &st = pg.strokes[order[j]];
        float s = cursor + (j == 0 ? 0.f : kStrokeGapMs);
        if (outStart) (*outStart)[order[j]] = s;
        cursor = s + (st.times.back() - st.times.front());
    }
    return cursor;
}

float page_duration_ms(const Doc &doc, int pageIndex) {
    if (pageIndex < 0 || pageIndex >= (int)doc.pages.size()) return 0.f;
    return compact_layout(doc.pages[pageIndex], nullptr);
}

Mat view_from_camera(float O, float P, float S, float screenW, float screenH) {
    Mat m;
    m.sx = m.sy = S;
    m.tx = screenW * 0.5f - S * O;
    m.ty = 700.f - S * P;  // 该系列文档的垂直基准实测为 700（不是 screenH/2）
    (void)screenH;
    return m;
}

bool render_page(const Doc &doc, int pageIndex, int outW, int outH, int mode,
                 const char *fontPath, Image &out, std::string &err, float timeMs,
                 const Mat *viewOverride) {
    if (pageIndex < 0 || pageIndex >= (int)doc.pages.size()) { err = "页码越界"; return false; }
    if (outW <= 0 || outH <= 0) { err = "输出尺寸非法"; return false; }
    const Page &pg = doc.pages[pageIndex];
    const float W = (float)outW, H = (float)outH;

    // 视图缩放（把 2560×1600 的页面坐标映射到输出尺寸）
    float vx = W / doc.screenW, vy = H / doc.screenH;
    Mat T = viewOverride ? *viewOverride : pg.transform;

    // 元素在 view 坐标下的矩形
    struct Item { int kind; int x, y, w, h; };  // kind: 0 img,1 txt,2 stroke
    std::vector<Item> items;
    auto to_view_rect = [&](const Mat &m, float cw, float ch, int &x, int &y, int &w, int &h) {
        float px = T.sx * m.tx + T.tx;
        float py = T.sy * m.ty + T.ty;
        float pw = cw * m.sx * T.sx;
        float ph = ch * m.sy * T.sy;
        x = (int)lroundf(px * vx);
        y = (int)lroundf(py * vy);
        w = (int)lroundf(pw * vx);
        h = (int)lroundf(ph * vy);
    };

    // 收集
    struct DrawImg { const Image *img; int x, y, w, h; };
    struct DrawTxt { const TxtElem *t; int x, y; int fs; };
    struct DrawStroke { std::vector<std::pair<float, float>> pts; float width; const Image *tex; };
    std::vector<DrawImg> dimgs;
    std::vector<DrawTxt> dtxts;
    std::vector<DrawStroke> dstrokes;

    for (auto &e : pg.images) {
        float cw = std::max(1.f, e.bound[2] - e.bound[0]);
        float ch = std::max(1.f, e.bound[3] - e.bound[1]);
        int x, y, w, h;
        to_view_rect(e.m, cw, ch, x, y, w, h);
        dimgs.push_back({&e.img, x, y, w, h});
        items.push_back({0, x, y, w, h});
    }
    for (auto &e : pg.texts) {
        int x, y, w, h;
        to_view_rect(e.m, e.boxW, e.boxH, x, y, w, h);
        int fs = std::max(12, (int)lroundf(e.fontUnit * T.sx * vx * 0.5f));
        dtxts.push_back({&e, x, y, fs});
        items.push_back({1, x, y, w, h});
    }
    std::vector<float> cstart;
    if (timeMs >= 0.f) compact_layout(pg, &cstart);

    // 运镜：找到当前正在写的那一笔，用它真实起点时刻去查镜头关键帧
    if (timeMs >= 0.f && !viewOverride && !pg.cams.empty()) {
        int cur = -1;
        for (size_t j = 0; j < pg.strokes.size(); j++) {
            if (j >= cstart.size() || cstart[j] < 0.f) continue;
            if (timeMs >= cstart[j]) cur = (int)j;
        }
        if (cur >= 0 && !pg.strokes[cur].times.empty()) {
            float rt = pg.strokes[cur].times.front();
            const CamKey *hit = nullptr;
            for (auto &k : pg.cams)
                if (k.t <= rt) hit = &k;
            if (!hit && !pg.cams.empty()) hit = &pg.cams.front();
            if (hit) T = view_from_camera(hit->O, hit->P, hit->S, doc.screenW, doc.screenH);
        }
    }

    for (auto &e : pg.strokes) {
        DrawStroke ds;
        ds.width = e.width * T.sx * vx;
        ds.tex = doc.texture(e.tex.empty() ? std::string("TE02.bmp") : e.tex);
        size_t limitPairs = e.pts.size() / 2;
        if (timeMs >= 0.f) {
            size_t si = (size_t)(&e - &pg.strokes[0]);
            float st0 = si < cstart.size() ? cstart[si] : -1.f;
            if (st0 < 0.f || e.times.empty() || timeMs < st0) continue;  // 这一笔还没开始
            float t0 = e.times.front();
            int k = 0;
            for (size_t j = 0; j < e.times.size(); j++)
                if (st0 + (e.times[j] - t0) <= timeMs) k = (int)j;
            limitPairs = std::min(limitPairs, (size_t)k + 1);
        }
        if (limitPairs < 2) continue;
        for (size_t i = 0; i + 1 < limitPairs * 2; i += 2) {
            float px = e.pts[i] * e.m.sx + e.m.tx;
            float py = e.pts[i + 1] * e.m.sy + e.m.ty;
            float X = (T.sx * px + T.tx) * vx;
            float Y = (T.sy * py + T.ty) * vy;
            ds.pts.push_back({X, Y});
        }
        if (ds.pts.size() >= 2) dstrokes.push_back(std::move(ds));
    }

    auto clip_ratio = [&]() {
        int n = 0;
        for (auto &it : items) {
            if (it.x < -0.15f * W || it.y < -0.15f * H ||
                it.x + it.w > 1.15f * W || it.y + it.h > 1.15f * H) n++;
        }
        return items.empty() ? 0.f : (float)n / items.size();
    };
    bool useView = (mode == MODE_VIEW) || (mode == MODE_AUTO && clip_ratio() <= 0.6f);

    out.fill(outW, outH, 255, 255, 255, 255);

    if (useView) {
        for (auto &d : dimgs) blit(out, *d.img, d.x, d.y, d.w, d.h, true);
        std::string fp = fontPath && *fontPath ? fontPath : find_cjk_font();
#ifdef HHT_HAVE_FREETYPE
        if (!fp.empty())
            for (auto &d : dtxts) draw_text(out, d.t->text, d.x, d.y, d.fs, fp.c_str());
#else
        (void)fp;
#endif
        for (auto &s : dstrokes) draw_stroke_textured(out, s.pts, s.width, s.tex, 150);
        return true;
    }

    // fit：内容包围盒铺满
    float mnx = 1e18f, mny = 1e18f, mxx = -1e18f, mxy = -1e18f;
    for (auto &d : dimgs) {
        mnx = std::min(mnx, (float)d.x); mny = std::min(mny, (float)d.y);
        mxx = std::max(mxx, (float)(d.x + d.w)); mxy = std::max(mxy, (float)(d.y + d.h));
    }
    for (auto &s : dstrokes)
        for (auto &p : s.pts) {
            mnx = std::min(mnx, p.first); mny = std::min(mny, p.second);
            mxx = std::max(mxx, p.first); mxy = std::max(mxy, p.second);
        }
    if (dimgs.empty() && dstrokes.empty()) return true;
    float bw = std::max(1.f, mxx - mnx), bh = std::max(1.f, mxy - mny);
    float sc = std::min(W / bw, H / bh);
    float ox = (W - bw * sc) / 2 - mnx * sc;
    float oy = (H - bh * sc) / 2 - mny * sc;

    for (auto &d : dimgs) {
        int x = (int)lroundf(d.x * sc + ox), y = (int)lroundf(d.y * sc + oy);
        int w = (int)lroundf(d.w * sc), h = (int)lroundf(d.h * sc);
        blit(out, *d.img, x, y, w, h, true);
    }
    std::string fp = fontPath && *fontPath ? fontPath : find_cjk_font();
#ifdef HHT_HAVE_FREETYPE
    if (!fp.empty())
        for (auto &d : dtxts) {
            int x = (int)lroundf(d.x * sc + ox), y = (int)lroundf(d.y * sc + oy);
            draw_text(out, d.t->text, x, y, std::max(12, (int)lroundf(d.fs * sc)), fp.c_str());
        }
#else
    (void)fp;
#endif
    for (auto &s : dstrokes) {
        std::vector<std::pair<float, float>> p2;
        for (auto &p : s.pts) p2.push_back({p.first * sc + ox, p.second * sc + oy});
        draw_stroke_textured(out, p2, s.width * sc, s.tex, 150);
    }
    return true;
}


// ─────────────────── 全局回放：时间轴 + 世界画布 + 镜头 ───────────────────

static Mat mat_mul(const Mat &a, const Mat &b) {  // 返回 a∘b
    Mat r;
    r.sx = a.sx * b.sx;
    r.sy = a.sy * b.sy;
    r.tx = a.sx * b.tx + a.tx;
    r.ty = a.sy * b.ty + a.ty;
    return r;
}

Timeline build_timeline(const Doc &doc, float gapMs, float tailMs) {
    Timeline tl;
    struct Raw { int p, i; double r0, r1; };
    std::vector<Raw> raw;
    for (int p = 0; p < (int)doc.pages.size(); p++)
        for (int i = 0; i < (int)doc.pages[p].strokes.size(); i++) {
            const auto &st = doc.pages[p].strokes[i];
            if (st.times.size() < 2) continue;
            double r0 = st.times.front();
            double r1 = r0 + (st.times.back() - st.times.front());
            raw.push_back({p, i, r0, r1});
        }
    if (raw.empty()) return tl;
    std::sort(raw.begin(), raw.end(), [](const Raw &a, const Raw &b) { return a.r0 < b.r0; });

    double cursor = 0.0, prevEnd = raw[0].r0;
    for (auto &r : raw) {
        double gap = r.r0 - prevEnd;
        if (gap > 0) cursor += std::min(gap * 0.35, (double)gapMs);
        StrokeSpan sp;
        sp.page = r.p; sp.idx = r.i;
        sp.r0 = r.r0; sp.r1 = r.r1;
        sp.c0 = cursor;
        sp.c1 = cursor + (r.r1 - r.r0);
        tl.spans.push_back(sp);
        cursor = sp.c1;
        prevEnd = std::max(prevEnd, r.r1);
        tl.realEnd = std::max(tl.realEnd, r.r1);
    }
    // 时间轴的真实终点取「最后一笔」与「最后一个镜头」的较晚者，
    // 否则尾部讲解段会被压在最后一笔附近，镜头看起来是静止的。
    for (auto &pg : doc.pages)
        for (auto &k : pg.cams)
            tl.realEnd = std::max(tl.realEnd, (double)k.t);
    cursor += tailMs;
    tl.duration = cursor;
    return tl;
}

double real_from_compact(const Timeline &tl, double tc) {
    if (tl.spans.empty()) return 0.0;
    if (tc <= tl.spans.front().c0) return tl.spans.front().r0;
    int lo = 0, hi = (int)tl.spans.size() - 1, idx = -1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (tl.spans[mid].c0 <= tc) { idx = mid; lo = mid + 1; }
        else hi = mid - 1;
    }
    if (idx < 0) return tl.spans.front().r0;
    const StrokeSpan &s = tl.spans[idx];
    if (tc <= s.c1) return s.r0 + (tc - s.c0);
    if (idx + 1 < (int)tl.spans.size()) {
        const StrokeSpan &n = tl.spans[idx + 1];
        double span = std::max(1e-6, n.c0 - s.c1);
        double f = (tc - s.c1) / span;
        return s.r1 + f * (n.r0 - s.r1);
    }
    double span = std::max(1e-6, tl.duration - s.c1);
    double f = (tc - s.c1) / span;
    return s.r1 + f * (tl.realEnd - s.r1 + 1.0);
}


FrameView frame_view(const Doc &doc, const Timeline &tl, float compactMs) {
    FrameView fv;
    if (doc.pages.empty()) return fv;

    // 当前正在写（或刚写完）的一笔，决定看哪一页和镜头往哪推
    const StrokeSpan *act = nullptr;
    for (auto &sp : tl.spans)
        if (compactMs >= sp.c0) act = &sp;

    int pi = act ? act->page : 0;
    if (pi < 0 || pi >= (int)doc.pages.size()) pi = 0;
    const Page &pg = doc.pages[pi];
    float baseS = pg.transform.sx > 1e-6f ? pg.transform.sx : 1.f;

    // 缩放档位：沿用 cnd 真实的 S（0.5/1.15/1.82/3.17 四档），但只相对页默认缩放做温和推拉
    double tr = real_from_compact(tl, compactMs);
    float S = baseS;
    bool haveS = false;
    for (auto &q : doc.pages)
        for (auto &k : q.cams)
            if (k.t <= tr && k.S > 0.f) { S = k.S; haveS = true; }
    if (haveS) S = std::min(baseS * 1.35f, std::max(baseS * 0.85f, S));
    else S = baseS;

    // 视口中心 = 页默认中心 与「当前这笔已写部分的均值点」加权
    float cx = (doc.screenW * 0.5f - pg.transform.tx) / baseS;
    float cy = (700.f - pg.transform.ty) / baseS;
    if (act) {
        const auto &e = doc.pages[act->page].strokes[act->idx];
        size_t n = e.pts.size() / 2;
        if (n > 0) {
            int k = 0;
            if (!e.times.empty()) {
                double t0 = e.times.front();
                for (size_t j = 0; j < e.times.size(); j++)
                    if (act->c0 + (e.times[j] - t0) <= (double)compactMs) k = (int)j;
            }
            k = std::min((int)n - 1, std::max(0, k));
            float ax = 0, ay = 0;
            int cnt = 0;
            for (int i = 0; i <= k; i++) { ax += e.pts[2 * i]; ay += e.pts[2 * i + 1]; cnt++; }
            if (cnt) {
                ax = ax / cnt * e.m.sx + e.m.tx;
                ay = ay / cnt * e.m.sy + e.m.ty;
                cx = 0.62f * cx + 0.38f * ax;
                cy = 0.62f * cy + 0.38f * ay;
            }
        }
    }

    fv.page = pi;
    fv.ox = cx;
    fv.oy = cy;
    fv.s = S;
    return fv;
}

bool render_page_flat(const Doc &doc, int pageIndex, int outW, int outH,
                      const char *fontPath, Image &out, std::string &err) {
    // 单位矩阵 = 页内坐标直接映射到输出像素，供插件把整页做成一张纹理
    Mat id;
    id.sx = id.sy = 1.f;
    id.tx = id.ty = 0.f;
    return render_page(doc, pageIndex, outW, outH, MODE_VIEW, fontPath, out, err, -1.f, &id);
}

bool render_ink(const Doc &doc, const Timeline &tl, float compactMs, int outW, int outH,
                Image &out, std::string &err) {
    if (outW <= 0 || outH <= 0) { err = "输出尺寸非法"; return false; }
    FrameView fv = frame_view(doc, tl, compactMs);
    if (fv.page < 0 || fv.page >= (int)doc.pages.size()) { err = "页码越界"; return false; }
    const Page &pg = doc.pages[fv.page];
    out.fill(outW, outH, 0, 0, 0, 0);

    const float vx = (float)outW / doc.screenW, vy = (float)outH / doc.screenH;
    Mat T = view_from_camera(fv.ox, fv.oy, fv.s, doc.screenW, doc.screenH);

    for (int si = 0; si < (int)pg.strokes.size(); si++) {
        const auto &e = pg.strokes[si];
        const StrokeSpan *sp = tl.find(fv.page, si);
        size_t limitPairs = e.pts.size() / 2;
        if (sp) {
            if ((double)compactMs < sp->c0) continue;
            if (!e.times.empty()) {
                double t0 = e.times.front();
                int k = 0;
                for (size_t j = 0; j < e.times.size(); j++)
                    if (sp->c0 + (e.times[j] - t0) <= (double)compactMs) k = (int)j;
                limitPairs = std::min(limitPairs, (size_t)k + 1);
            }
        }
        if (limitPairs < 2) continue;
        Mat m = mat_mul(T, e.m);
        std::vector<std::pair<float, float>> pts;
        pts.reserve(limitPairs);
        for (size_t i = 0; i + 1 < limitPairs * 2; i += 2)
            pts.push_back({(e.pts[i] * m.sx + m.tx) * vx, (e.pts[i + 1] * m.sy + m.ty) * vy});
        if (pts.size() >= 2) {
            const Image *tex = doc.texture(e.tex.empty() ? std::string("TE02.bmp") : e.tex);
            draw_stroke_textured(out, pts, e.width * T.sx * vx, tex, 150);
        }
    }
    return true;
}

bool render_frame(const Doc &doc, const Timeline &tl, float compactMs, int outW, int outH,
                  const char *fontPath, Image &out, std::string &err) {
    if (outW <= 0 || outH <= 0) { err = "输出尺寸非法"; return false; }
    const float W = (float)outW, H = (float)outH;
    const float vx = W / doc.screenW, vy = H / doc.screenH;

    // 1) 汇总所有页的镜头（带所属页），按真实时间排序。
    //    注意：镜头 (O,P,S) 与页的 Transform 是同一层语义（Transform 就是该页的初始镜头），
    //    绝不能把 lens 与 pg.transform 相乘，否则会二次缩放。
    struct GCam { float t, O, P, S; int page; };

    FrameView fv = frame_view(doc, tl, compactMs);
    int lensPage = fv.page;
    Mat lens = view_from_camera(fv.ox, fv.oy, fv.s, doc.screenW, doc.screenH);
    bool haveLens = true;
    (void)haveLens;

    out.fill(outW, outH, 248, 248, 250, 255);

    std::string fp = fontPath && *fontPath ? fontPath : find_cjk_font();

    // 3) 只渲染镜头当前所指的那一页：screen = lens ∘ elem.transform
    //    （cnd 的镜头推拉本身就承担了"翻页"——它是把镜头平移到另一页的默认视图）
    for (int pi = 0; pi < (int)doc.pages.size(); pi++) {
        if (haveLens && pi != lensPage) continue;
        const Page &pg = doc.pages[pi];
        Mat eff = haveLens ? lens : pg.transform;

        for (auto &e : pg.images) {
            Mat m = mat_mul(eff, e.m);
            float cw = std::max(1.f, e.bound[2] - e.bound[0]);
            float ch = std::max(1.f, e.bound[3] - e.bound[1]);
            int x = (int)lroundf(m.tx * vx), y = (int)lroundf(m.ty * vy);
            int w = (int)lroundf(cw * m.sx * vx), h = (int)lroundf(ch * m.sy * vy);
            if (x > outW || y > outH || x + w < 0 || y + h < 0) continue;
            blit(out, e.img, x, y, w, h, true);
        }
        for (auto &e : pg.texts) {
            Mat m = mat_mul(eff, e.m);
            int x = (int)lroundf(m.tx * vx), y = (int)lroundf(m.ty * vy);
            int fs = std::max(10, (int)lroundf(e.fontUnit * eff.sx * vx * 0.5f));
            if (x > outW || y > outH) continue;
#ifdef HHT_HAVE_FREETYPE
            if (!fp.empty()) draw_text(out, e.text, x, y, fs, fp.c_str());
#endif
        }
        for (int si = 0; si < (int)pg.strokes.size(); si++) {
            const auto &e = pg.strokes[si];
            const StrokeSpan *sp = tl.find(pi, si);
            size_t limitPairs = e.pts.size() / 2;
            if (sp) {
                if ((double)compactMs < sp->c0) continue;       // 还没写到这一笔
                if (!e.times.empty()) {
                    double t0 = e.times.front();
                    int k = 0;
                    for (size_t j = 0; j < e.times.size(); j++)
                        if (sp->c0 + (e.times[j] - t0) <= (double)compactMs) k = (int)j;
                    limitPairs = std::min(limitPairs, (size_t)k + 1);
                }
            }
            if (limitPairs < 2) continue;
            Mat m = mat_mul(eff, e.m);
            std::vector<std::pair<float, float>> pts;
            pts.reserve(limitPairs);
            for (size_t i = 0; i + 1 < limitPairs * 2; i += 2) {
                float px = e.pts[i] * m.sx + m.tx;
                float py = e.pts[i + 1] * m.sy + m.ty;
                pts.push_back({px * vx, py * vy});
            }
            if (pts.size() >= 2) {
                const Image *tex = doc.texture(e.tex.empty() ? std::string("TE02.bmp") : e.tex);
                draw_stroke_textured(out, pts, e.width * eff.sx * vx, tex, 150);
            }
        }
    }
    return true;
}

// ───────────────────────────── PNG 输出 ─────────────────────────────

static void wr32(std::vector<uint8_t> &v, uint32_t x) {
    v.push_back((uint8_t)(x >> 24)); v.push_back((uint8_t)(x >> 16));
    v.push_back((uint8_t)(x >> 8)); v.push_back((uint8_t)x);
}
static void chunk(std::vector<uint8_t> &out, const char *type, const std::vector<uint8_t> &data) {
    wr32(out, (uint32_t)data.size());
    std::vector<uint8_t> td(type, type + 4);
    td.insert(td.end(), data.begin(), data.end());
    out.insert(out.end(), td.begin(), td.end());
    uint32_t c = crc32(0, td.data(), (uInt)td.size());
    wr32(out, c);
}

bool write_png(const char *path, const Image &img, std::string &err) {
    if (!img.ok()) { err = "图像为空"; return false; }
    std::vector<uint8_t> raw;
    raw.reserve((size_t)img.h * (img.w * 4 + 1));
    for (int y = 0; y < img.h; y++) {
        raw.push_back(0);
        raw.insert(raw.end(), img.rgba.begin() + (size_t)y * img.w * 4,
                   img.rgba.begin() + (size_t)(y + 1) * img.w * 4);
    }
    uLongf clen = compressBound((uLong)raw.size());
    std::vector<uint8_t> comp(clen);
    if (compress2(comp.data(), &clen, raw.data(), (uLong)raw.size(), 6) != Z_OK) { err = "zlib 压缩失败"; return false; }
    comp.resize(clen);

    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    std::vector<uint8_t> ihdr;
    wr32(ihdr, (uint32_t)img.w); wr32(ihdr, (uint32_t)img.h);
    ihdr.push_back(8); ihdr.push_back(6); ihdr.push_back(0); ihdr.push_back(0); ihdr.push_back(0);
    chunk(png, "IHDR", ihdr);
    chunk(png, "IDAT", comp);
    chunk(png, "IEND", {});

    FILE *f = fopen(path, "wb");
    if (!f) { err = "无法写文件"; return false; }
    fwrite(png.data(), 1, png.size(), f);
    fclose(f);
    return true;
}


// ───────────────────────── .enbx（希沃白板5 课件） ─────────────────────────
// 实测格式（希沃白板5 3.x 导出）：
//   Board.xml                     SlideWidth/SlideHeight（1280x720）+ 页序
//   Slides/Slide_N.xml            每页元素：文字、字体、颜色、X/Y/W/H
//   SlideThumbnails/Slide_N.png   每页整页渲染图 ← 直接就是成品帧
//   thumbnail.png                 封面 240x135
// 所有条目 method=0（store，不压缩），ZipCrypto 也没启用，口令传空即可。

static int xml_int(const std::string &s, const char *tag) {
    std::string open = std::string("<") + tag + ">";
    size_t p = s.find(open);
    if (p == std::string::npos) return -1;
    p += open.size();
    size_t q = s.find('<', p);
    if (q == std::string::npos) return -1;
    return atoi(s.substr(p, q - p).c_str());
}

bool load_enbx_pages(const char *path, std::vector<Image> &pages, int &w, int &h, std::string &err) {
    pages.clear();
    w = 1280; h = 720;
    std::vector<uint8_t> z;
    if (!read_file(path, z, err)) return false;
    std::vector<ZipEntry> list;
    if (!parse_central(z, list, err)) return false;

    bool sawBoard = false;
    for (auto &e : list) {
        if (e.name != "Board.xml") continue;
        std::vector<uint8_t> b; std::string er;
        if (!extract(z, e, "", b, er)) break;
        std::string s((const char *)b.data(), b.size());
        int vw = xml_int(s, "SlideWidth"), vh = xml_int(s, "SlideHeight");
        if (vw > 0) w = vw;
        if (vh > 0) h = vh;
        sawBoard = true;
    }
    if (!sawBoard) logmsg("[enbx] 没找到 Board.xml，按 1280x720 处理");

    struct Hit { int num; const ZipEntry *e; };
    std::vector<Hit> hits;
    const char *pre = "SlideThumbnails/";
    const size_t plen = strlen(pre);
    for (auto &e : list) {
        if (e.name.size() <= plen + 4 || e.name.compare(0, plen, pre) != 0) continue;
        if (e.name.compare(e.name.size() - 4, 4, ".png") != 0) continue;
        // 名字形如 "SlideThumbnails/Slide_0.png"，取最后一个 '_' 到 '.' 之间的页号
        size_t us = e.name.rfind('_');
        size_t dot = e.name.rfind('.');
        if (us == std::string::npos || dot == std::string::npos || dot <= us + 1) continue;
        int num = atoi(e.name.substr(us + 1, dot - us - 1).c_str());
        hits.push_back({num, &e});
    }
    if (hits.empty()) { err = ".enbx 里没找到整页图 SlideThumbnails/*.png"; return false; }
    std::sort(hits.begin(), hits.end(), [](const Hit &a, const Hit &b) { return a.num < b.num; });

    for (auto &t : hits) {
        std::vector<uint8_t> b; std::string er;
        if (!extract(z, *t.e, "", b, er)) { err = er; return false; }
        Image im; std::string perr;
        if (!png_to_image(b.data(), b.size(), im, perr)) {
            err = "第 " + std::to_string(t.num) + " 页图解码失败: " + perr;
            return false;
        }
        pages.push_back(std::move(im));
    }
    logmsg("[enbx] %s：%d 页，%dx%d", path, (int)pages.size(), w, h);
    return true;
}

// ───────────────────── .enbx 页内音视频（抽资源 + 定位） ─────────────────────
// 结构实测：
//   Slides/Slide_N.xml 里 <Video>/<Audio> 元素带
//     <Source>id://<hash></Source>  资源 id
//     <X>/<Y>/<Width>/<Height>      页内矩形（1280x720 坐标系）
//     <ClipStart>                   起播偏移（毫秒）
//     <Volume>                      0..1
//     <MediaName>                   原始文件名（仅展示）
//     <ElementBehavior><IsAutoPlay> 希沃里是否自动播
//   Reference.xml: <Relationship><Id>hash</Id><Target>Resources\x.mp4</Target>

static std::string tag_text(const std::string &s, const char *tag) {
    std::string open = std::string("<") + tag + ">";
    size_t p = s.find(open);
    if (p == std::string::npos) return std::string();
    p += open.size();
    size_t q = s.find("</", p);
    if (q == std::string::npos) return std::string();
    return s.substr(p, q - p);
}

static float tag_float(const std::string &s, const char *tag, float def = 0.f) {
    std::string v = tag_text(s, tag);
    if (v.empty()) return def;
    return (float)atof(v.c_str());
}

static std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return std::string();
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static std::string base_name(const std::string &p) {
    size_t i = p.find_last_of("/\\");
    return (i == std::string::npos) ? p : p.substr(i + 1);
}

static void mkdir_p(const std::string &dir) {
#ifdef _WIN32
    // Windows 下逐级创建（驱动盘符段如 "C:" 也要处理）
    std::string cur;
    for (size_t i = 0; i <= dir.size(); i++) {
        if (i == dir.size() || dir[i] == '/' || dir[i] == '\\') {
            cur = dir.substr(0, i);
            if (cur.size() > 2 && cur.compare(cur.size() - 1, 1, ":") != 0) _mkdir(cur.c_str());
        }
    }
#else
    std::string cur;
    for (size_t i = 0; i <= dir.size(); i++) {
        if (i == dir.size() || dir[i] == '/') {
            cur = dir.substr(0, i);
            if (!cur.empty()) mkdir(cur.c_str(), 0755);
        }
    }
#endif
}

static long file_size_of(const std::string &p) {
    struct stat st;
    if (stat(p.c_str(), &st) != 0) return -1;
    return (long)st.st_size;
}

static bool write_bytes(const std::string &p, const std::vector<uint8_t> &b) {
    FILE *f = fopen(p.c_str(), "wb");
    if (!f) return false;
    size_t n = b.empty() ? 0 : fwrite(b.data(), 1, b.size(), f);
    fclose(f);
    return n == b.size();
}

bool load_enbx_media(const char *path, const char *cache_root, std::vector<EnbxMediaItem> &out,
                     std::string &err) {
    out.clear();
    std::vector<uint8_t> z;
    if (!read_file(path, z, err)) return false;
    std::vector<ZipEntry> list;
    if (!parse_central(z, list, err)) return false;

    // ① Reference.xml：资源 id → 包内路径
    std::map<std::string, std::string> ref;
    for (auto &e : list) {
        if (e.name != "Reference.xml") continue;
        std::vector<uint8_t> b;
        std::string er;
        if (!extract(z, e, "", b, er)) break;
        std::string s((const char *)b.data(), b.size());
        size_t p = 0;
        while (true) {
            size_t a = s.find("<Relationship>", p);
            if (a == std::string::npos) break;
            size_t bEnd = s.find("</Relationship>", a);
            if (bEnd == std::string::npos) break;
            std::string blk = s.substr(a, bEnd - a + 15);
            std::string id = trim(tag_text(blk, "Id"));
            std::string tgt = trim(tag_text(blk, "Target"));
            if (!id.empty() && !tgt.empty()) {
                for (auto &c : tgt)
                    if (c == '\\') c = '/';
                ref[id] = tgt;
            }
            p = bEnd + 15;
        }
    }

    // ② 页序：Board.xml 的 Slides/Item 顺序 → 每个 Slide_N.xml 的 <Id>
    std::vector<std::string> order;
    for (auto &e : list) {
        if (e.name != "Board.xml") continue;
        std::vector<uint8_t> b;
        std::string er;
        if (!extract(z, e, "", b, er)) break;
        std::string s((const char *)b.data(), b.size());
        size_t p = s.find("<Slides>");
        if (p == std::string::npos) break;
        size_t e2 = s.find("</Slides>", p);
        std::string blk = s.substr(p, e2 == std::string::npos ? std::string::npos : e2 - p);
        size_t q = 0;
        while (true) {
            size_t a = blk.find("<Item>", q);
            if (a == std::string::npos) break;
            size_t bEnd = blk.find("</Item>", a);
            if (bEnd == std::string::npos) break;
            order.push_back(trim(blk.substr(a + 6, bEnd - a - 6)));
            q = bEnd + 7;
        }
    }

    // Slide_N.xml → 页号 + 文件，按 N 排序（与 load_enbx_pages 的取图顺序一致）
    struct SlideFile {
        int num;
        const ZipEntry *e;
        std::string id;
    };
    std::vector<SlideFile> slides;
    for (auto &e : list) {
        const std::string pre = "Slides/Slide_";
        if (e.name.size() <= pre.size() + 4) continue;
        if (e.name.compare(0, pre.size(), pre) != 0) continue;
        if (e.name.compare(e.name.size() - 4, 4, ".xml") != 0) continue;
        size_t us = e.name.rfind('_');
        size_t dot = e.name.rfind('.');
        if (us == std::string::npos || dot == std::string::npos || dot <= us + 1) continue;
        int num = atoi(e.name.substr(us + 1, dot - us - 1).c_str());
        slides.push_back({num, &e, std::string()});
    }
    if (slides.empty()) return true;  // 没有 Slides，视为无媒体
    std::sort(slides.begin(), slides.end(),
              [](const SlideFile &a, const SlideFile &b) { return a.num < b.num; });

    // 缓存目录：<cache>/enbx_<文件名去扩展>_<包大小>
    std::string root = cache_root && *cache_root ? cache_root : std::string();
    if (root.empty()) {
        const char *home = getenv("HOME");
        root = std::string(home ? home : ".") + "/.cache/obs-hht";
    }
    std::string stem = base_name(path ? path : "");
    size_t dot2 = stem.find_last_of('.');
    if (dot2 != std::string::npos) stem = stem.substr(0, dot2);
    std::string packDir = root + "/enbx_" + stem + "_" + std::to_string((long long)z.size());
    mkdir_p(packDir);

    // ③ 逐页取媒体元素
    for (size_t i = 0; i < slides.size(); i++) {
        std::vector<uint8_t> b;
        std::string er;
        if (!extract(z, *slides[i].e, "", b, er)) continue;
        std::string s((const char *)b.data(), b.size());

        for (int kind = 0; kind < 2; kind++) {
            const char *open = kind == 0 ? "<Video>" : "<Audio>";
            const char *close = kind == 0 ? "</Video>" : "</Audio>";
            size_t p = 0;
            while (true) {
                size_t a = s.find(open, p);
                if (a == std::string::npos) break;
                size_t bEnd = s.find(close, a);
                if (bEnd == std::string::npos) break;
                std::string blk = s.substr(a, bEnd - a + strlen(close));
                p = bEnd + strlen(close);

                EnbxMediaItem it;
                it.video = (kind == 0);
                it.page = (int)i;  // 与整页图顺序一致
                it.x = tag_float(blk, "X");
                it.y = tag_float(blk, "Y");
                it.w = tag_float(blk, "Width");
                it.h = tag_float(blk, "Height");
                it.clip_ms = tag_float(blk, "ClipStart");
                float vol = tag_float(blk, "Volume", 1.f);
                it.volume = vol > 0.f && vol <= 1.f ? vol : 1.f;
                std::string beh = tag_text(blk, "ElementBehavior");
                it.autoplay = trim(tag_text(beh, "IsAutoPlay")) == "True";
                it.loop = trim(tag_text(beh, "IsLoopPlay")) == "True";

                std::string src = trim(tag_text(blk, "Source"));
                std::string id = src;
                if (id.compare(0, 5, "id://") == 0) id = id.substr(5);
                if (id.empty()) continue;

                std::string res;
                auto f = ref.find(id);
                if (f != ref.end()) res = f->second;
                if (res.empty()) continue;

                // 抽到缓存（大小一致就不重复写 20 MB）
                for (auto &c : res)
                    if (c == '\\') c = '/';
                const ZipEntry *ze = nullptr;
                for (auto &e : list)
                    if (e.name == res) {
                        ze = &e;
                        break;
                    }
                if (!ze) {
                    logmsg("[enbx] 资源不在包里: %s", res.c_str());
                    continue;
                }
                std::string local = packDir + "/" + base_name(res);
                long have = file_size_of(local);
                if (have != (long)ze->usize && have != (long)ze->csize) {
                    std::vector<uint8_t> data;
                    std::string e2;
                    if (!extract(z, *ze, "", data, e2)) {
                        logmsg("[enbx] 抽资源失败 %s: %s", res.c_str(), e2.c_str());
                        continue;
                    }
                    if (!write_bytes(local, data)) {
                        logmsg("[enbx] 写缓存失败: %s", local.c_str());
                        continue;
                    }
                }
                it.res = res;
                it.local = local;
                out.push_back(it);
            }
        }
    }

    logmsg("[enbx] 媒体元素 %d 个，缓存目录 %s", (int)out.size(), packDir.c_str());
    return true;
}

// ───────────────────── .enbx 页面 XML（转场 / 对象动画） ─────────────────────
bool enbx_load_slide_xml(const char *path, std::vector<std::string> &xmls, std::string &err) {
    xmls.clear();
    std::vector<uint8_t> z;
    if (!read_file(path, z, err)) return false;
    std::vector<ZipEntry> list;
    if (!parse_central(z, list, err)) return false;

    struct Hit { int num; const ZipEntry *e; };
    std::vector<Hit> hits;
    const char *pre = "Slides/Slide_";
    const size_t plen = strlen(pre);
    for (auto &e : list) {
        if (e.name.size() <= plen + 4 || e.name.compare(0, plen, pre) != 0) continue;
        if (e.name.compare(e.name.size() - 4, 4, ".xml") != 0) continue;
        int num = atoi(e.name.substr(plen, e.name.size() - plen - 4).c_str());
        hits.push_back({num, &e});
    }
    if (hits.empty()) { err = ".enbx 里没找到 Slides/Slide_N.xml"; return false; }
    std::sort(hits.begin(), hits.end(), [](const Hit &a, const Hit &b) { return a.num < b.num; });

    for (auto &t : hits) {
        std::vector<uint8_t> b; std::string er;
        if (!extract(z, *t.e, "", b, er)) { err = er; return false; }
        xmls.emplace_back((const char *)b.data(), b.size());
    }
    logmsg("[enbx] 页面 XML %d 份", (int)xmls.size());
    return true;
}

}  // namespace hht
