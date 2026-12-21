// png_decode.cpp —— 极简 PNG 解码器
#include "png_decode.hpp"

#include <cstdio>
#include <cstring>
#include <vector>

#include <zlib.h>

namespace hht {

static uint32_t rd32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

// Paeth 预测（PNG 规范）
static inline int paeth(int a, int b, int c) {
    int p = a + b - c;
    int pa = p > a ? p - a : a - p;
    int pb = p > b ? p - b : b - p;
    int pc = p > c ? p - c : c - p;
    if (pa <= pb && pa <= pc) return a;
    if (pb <= pc) return b;
    return c;
}

bool png_to_image(const uint8_t *data, size_t n, Image &out, std::string &err) {
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (n < 8 || memcmp(data, sig, 8) != 0) { err = "不是 PNG"; return false; }

    int w = 0, h = 0;
    int bitDepth = 0, colorType = 0, interlace = 0;
    std::vector<uint8_t> idat;
    bool gotIHDR = false;

    size_t p = 8;
    while (p + 8 <= n) {
        uint32_t len = rd32(data + p);
        const char *type = (const char *)(data + p + 4);
        const uint8_t *body = data + p + 8;
        if (p + 12 + len > n) break;

        if (!memcmp(type, "IHDR", 4) && len >= 13) {
            w = (int)rd32(body);
            h = (int)rd32(body + 4);
            bitDepth = body[8];
            colorType = body[9];
            interlace = body[12];
            gotIHDR = true;
        } else if (!memcmp(type, "IDAT", 4)) {
            idat.insert(idat.end(), body, body + len);
        } else if (!memcmp(type, "IEND", 4)) {
            break;
        }
        p += 12 + len;
    }

    if (!gotIHDR || w <= 0 || h <= 0) { err = "PNG 头缺失"; return false; }
    if (bitDepth != 8) { err = "只支持 8bit PNG"; return false; }
    if (interlace != 0) { err = "不支持隔行 PNG"; return false; }
    if (colorType != 2 && colorType != 6 && colorType != 0) {
        err = "只支持 RGB/RGBA/灰度 PNG";
        return false;
    }
    if (idat.empty()) { err = "PNG 无数据"; return false; }

    const int channels = (colorType == 2) ? 3 : (colorType == 6 ? 4 : 1);
    const size_t stride = (size_t)w * channels;
    std::vector<uint8_t> raw((stride + 1) * (size_t)h);
    uLongf outLen = (uLongf)raw.size();
    int zr = uncompress(raw.data(), &outLen, idat.data(), (uLong)idat.size());
    if (zr != Z_OK) { err = "PNG inflate 失败"; return false; }
    if (outLen < raw.size()) raw.resize(outLen);

    // 逐行反滤波
    std::vector<uint8_t> img((size_t)w * h * channels);
    const size_t bpp = channels;
    for (int y = 0; y < h; y++) {
        const uint8_t *src = raw.data() + (size_t)y * (stride + 1);
        uint8_t filter = src[0];
        src++;
        uint8_t *cur = img.data() + (size_t)y * stride;
        const uint8_t *prev = y > 0 ? img.data() + (size_t)(y - 1) * stride : nullptr;
        for (size_t x = 0; x < stride; x++) {
            int a = x >= bpp ? cur[x - bpp] : 0;
            int b = prev ? prev[x] : 0;
            int c = (prev && x >= bpp) ? prev[x - bpp] : 0;
            int v = src[x];
            switch (filter) {
                case 0: break;
                case 1: v += a; break;
                case 2: v += b; break;
                case 3: v += (a + b) / 2; break;
                case 4: v += paeth(a, b, c); break;
                default: err = "未知 PNG 滤波类型"; return false;
            }
            cur[x] = (uint8_t)v;
        }
    }

    out.fill(w, h, 0, 0, 0, 0);
    for (int y = 0; y < h; y++) {
        const uint8_t *src = img.data() + (size_t)y * stride;
        uint8_t *dst = out.rgba.data() + (size_t)y * w * 4;
        for (int x = 0; x < w; x++) {
            if (channels == 3) {
                dst[0] = src[0]; dst[1] = src[1]; dst[2] = src[2]; dst[3] = 255;
                src += 3;
            } else if (channels == 4) {
                dst[0] = src[0]; dst[1] = src[1]; dst[2] = src[2]; dst[3] = src[3];
                src += 4;
            } else {
                uint8_t g = src[0];
                dst[0] = dst[1] = dst[2] = g; dst[3] = 255;
                src += 1;
            }
            dst += 4;
        }
    }
    return true;
}

bool png_file_to_image(const char *path, Image &out, std::string &err) {
    FILE *f = fopen(path, "rb");
    if (!f) { err = std::string("打不开 ") + path; return false; }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); err = "文件为空"; return false; }
    std::vector<uint8_t> buf((size_t)sz);
    size_t got = fread(buf.data(), 1, buf.size(), f);
    fclose(f);
    if (got != buf.size()) { err = "读取不完整"; return false; }
    return png_to_image(buf.data(), buf.size(), out, err);
}

}  // namespace hht

namespace hht {

// ---------------- 极简 PNG 编码（RGBA8，只用 filter 0） ----------------
static void put32(std::vector<uint8_t> &v, uint32_t x) {
    v.push_back((uint8_t)(x >> 24)); v.push_back((uint8_t)(x >> 16));
    v.push_back((uint8_t)(x >> 8));  v.push_back((uint8_t)x);
}

static void put_chunk(std::vector<uint8_t> &out, const char *type,
                      const std::vector<uint8_t> &data) {
    put32(out, (uint32_t)data.size());
    size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    uLong c = crc32(0L, Z_NULL, 0);
    c = crc32(c, out.data() + start, (uInt)(4 + data.size()));
    put32(out, (uint32_t)c);
}

bool png_encode_rgba_mem(std::vector<uint8_t> &out, int w, int h, const uint8_t *rgba) {
    if (w <= 0 || h <= 0 || !rgba) return false;
    out.clear();
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    out.insert(out.end(), sig, sig + 8);

    std::vector<uint8_t> ihdr;
    put32(ihdr, (uint32_t)w); put32(ihdr, (uint32_t)h);
    ihdr.push_back(8);   // bit depth
    ihdr.push_back(6);   // color type RGBA
    ihdr.push_back(0); ihdr.push_back(0); ihdr.push_back(0);
    put_chunk(out, "IHDR", ihdr);

    // 原始扫描线：每行 1 字节 filter(0) + w*4 字节
    size_t stride = (size_t)w * 4;
    std::vector<uint8_t> raw((stride + 1) * (size_t)h);
    for (int y = 0; y < h; ++y) {
        uint8_t *row = raw.data() + (stride + 1) * (size_t)y;
        row[0] = 0;
        memcpy(row + 1, rgba + stride * (size_t)y, stride);
    }

    uLongf cap = compressBound((uLong)raw.size());
    std::vector<uint8_t> z(cap);
    if (compress2(z.data(), &cap, raw.data(), (uLong)raw.size(), 6) != Z_OK) return false;
    z.resize(cap);
    put_chunk(out, "IDAT", z);
    put_chunk(out, "IEND", std::vector<uint8_t>());
    return true;
}

bool png_encode_rgba(const char *path, int w, int h, const uint8_t *rgba) {
    std::vector<uint8_t> out;
    if (!png_encode_rgba_mem(out, w, h, rgba)) return false;
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    size_t n = fwrite(out.data(), 1, out.size(), f);
    fclose(f);
    return n == out.size();
}

}  // namespace hht
