// png_decode.hpp —— 极简 PNG 解码（只覆盖 8bit、非隔行、RGB/RGBA/Gray）
//
// 讲稿转出来的帧序列是 PNG，而核心库原本只自带 BMP 解码，
// 这里补一个够用的 PNG 读入（inflate 复用 zlib）。
#pragma once
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

#include "hht_core.hpp"

namespace hht {

// data/n 为完整 PNG 文件字节；失败时返回 false 并填 err
bool png_to_image(const uint8_t *data, size_t n, Image &out, std::string &err);

// 读磁盘上的 PNG 文件
bool png_file_to_image(const char *path, Image &out, std::string &err);

// 写 RGBA8 到内存/磁盘（回放取帧、投屏抓帧自查用）
bool png_encode_rgba_mem(std::vector<uint8_t> &out, int w, int h, const uint8_t *rgba);
bool png_encode_rgba(const char *path, int w, int h, const uint8_t *rgba);

}  // namespace hht
