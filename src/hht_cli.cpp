// hht_cli.cpp —— 独立命令行：把 .hht 渲染成整页 PNG（不依赖 libobs）
//
// 用法:
//   hht_render <输入.hht> [输出目录] [--mode view|fit|auto]
//              [--width 2560] [--height 1600] [--font 字体路径] [--pw 口令]
//              [--page N]
//
// 这个 CLI 和 OBS 插件共用同一份 hht_core，可用来离线验证渲染结果。
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "hht_core.hpp"
#include "deck.hpp"
#include "png_decode.hpp"
#include "net_source.hpp"

static void usage() {
    fputs("用法: hht_render <输入.hht> [输出目录] [--mode view|fit|auto] [--width N] [--height N]\n"
          "                 [--font 字体路径] [--pw 口令] [--page N]\n"
          "       hht_render --net <流地址> <输出目录> [--width N] [--height N] [--frames N] [--every N]\n"
          "                 流地址例: udp://0.0.0.0:9999  tcp://0.0.0.0:9999?listen=1\n"
          "                           http://192.168.1.5:8080/video  rtmp://...\n", stderr);
}

int main(int argc, char **argv) {
    if (argc < 2) { usage(); return 2; }
    const char *in = argv[1];
    std::string outdir = "out";
    int W = 2560, H = 1600;
    int mode = hht::MODE_AUTO;
    const char *font = nullptr;
    const char *pw = nullptr;
    int onlyPage = -1;
    float tAt = -1.f;
    float camO = 0, camP = 0, camS = 0;
    bool useCam = false;
    float frameAt = -1.f;   // 全局紧凑时间轴的某一时刻（ms）
    float animStep = 0.f;   // >0 表示整段回放，按该步长出帧
    bool deckMode = false;  // 输入是 xxx.deck 目录（PPT/希沃转出来的帧序列）
    std::string netUrl;     // 非空 = 网络投屏抓帧模式
    int netFrames = 30;     // 最多读多少帧
    int netEvery = 1;       // 每 N 帧存一张

    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--mode" && i + 1 < argc) {
            std::string m = argv[++i];
            mode = m == "view" ? hht::MODE_VIEW : m == "fit" ? hht::MODE_FIT : hht::MODE_AUTO;
        } else if (a == "--width" && i + 1 < argc) W = atoi(argv[++i]);
        else if (a == "--height" && i + 1 < argc) H = atoi(argv[++i]);
        else if (a == "--font" && i + 1 < argc) font = argv[++i];
        else if (a == "--pw" && i + 1 < argc) pw = argv[++i];
        else if (a == "--page" && i + 1 < argc) onlyPage = atoi(argv[++i]);
        else if (a == "--time" && i + 1 < argc) tAt = (float)atof(argv[++i]);  // 毫秒，按笔迹时间轴截断
        else if (a == "--cam" && i + 1 < argc) {  // 镜头：O,P,S
            const char *v = argv[++i];
            if (sscanf(v, "%f,%f,%f", &camO, &camP, &camS) == 3) useCam = true;
        }
        else if (a == "--deck") deckMode = true;
        else if (a == "--frame" && i + 1 < argc) frameAt = (float)atof(argv[++i]);
        else if (a == "--anim" && i + 1 < argc) animStep = (float)atof(argv[++i]);
        else if (a == "--net" && i + 1 < argc) netUrl = argv[++i];
        else if (a == "--frames" && i + 1 < argc) netFrames = atoi(argv[++i]);
        else if (a == "--every" && i + 1 < argc) netEvery = atoi(argv[++i]);
        else if (i > 1) outdir = a;
    }

    std::string err;

    // ── 网络投屏抓帧：验证插件里的接收链路真的能收到画面 ──
    if (!netUrl.empty()) {
        hht::NetStream ns;
        if (!ns.open(netUrl, W, H, 30)) {
            fprintf(stderr, "[net] 打开失败: %s\n", ns.last_error().c_str());
            return 1;
        }
        printf("[net] 已挂上 %s  ->  %dx%d rgba\n", netUrl.c_str(), W, H);
        printf("[net] ffmpeg: %s\n", ns.cmdline().c_str());
        fflush(stdout);
        if (netEvery < 1) netEvery = 1;
        int got = 0, saved = 0;
        for (int i = 0; i < netFrames; i++) {
            if (!ns.read_frame()) {
                fprintf(stderr, "[net] 断流于第 %d 帧: %s\n", i + 1, ns.last_error().c_str());
                break;
            }
            got++;
            if (i % netEvery) continue;
            char path[1024];
            snprintf(path, sizeof(path), "%s/net_%04d.png", outdir.c_str(), i);
            if (!hht::png_encode_rgba(path, W, H, ns.rgba())) {
                fprintf(stderr, "[net] 写 PNG 失败: %s\n", path);
                return 1;
            }
            saved++;
            printf("      -> %s  (第 %d 帧)\n", path, i + 1);
            fflush(stdout);
        }
        printf("[net] 共收到 %d 帧，落盘 %d 张\n", got, saved);
        return got > 0 ? 0 : 1;
    }

    if (deckMode) {
        hht::Deck deck;
        if (!hht::load_deck(in, deck, err)) {
            fprintf(stderr, "[deck] 读取失败: %s\n", err.c_str());
            return 1;
        }
        float dur = deck.duration();
        printf("[deck] %s：%d 页  %dx%d  总时长 %.1f 秒\n", deck.title.c_str(),
               (int)deck.pages.size(), deck.w, deck.h, dur / 1000.0);
        fflush(stdout);
        float t0 = frameAt >= 0.f ? frameAt : 0.f;
        float step = animStep > 0.f ? animStep : 1e9f;
        for (float t = t0; t <= dur + 0.5f; t += step) {
            hht::Image im;
            if (!hht::render_deck(deck, t, W, H, im, err)) {
                fprintf(stderr, "[deck] 渲染失败 t=%.0f: %s\n", t, err.c_str());
                return 1;
            }
            char path[1024];
            snprintf(path, sizeof(path), "%s/frame_%05d.png", outdir.c_str(), (int)t);
            if (!hht::write_png(path, im, err)) {
                fprintf(stderr, "[deck] 写 PNG 失败: %s\n", err.c_str());
                return 1;
            }
            printf("      -> %s  (t=%.0f ms, 第 %d 页)\n", path, t, deck.page_at(t) + 1);
            fflush(stdout);
            if (animStep <= 0.f) break;
        }
        return 0;
    }

    hht::Doc doc;
    if (!hht::load(in, pw, doc, err)) {
        fprintf(stderr, "[hht] 解析失败: %s\n", err.c_str());
        return 1;
    }
    printf("[hht] 页数=%zu  屏幕=%gx%g  HHT版本=%d  素材=%zu\n", doc.pages.size(),
           doc.screenW, doc.screenH, doc.hhtVersion, doc.textures.size());
    for (size_t i = 0; i < doc.pages.size(); i++) {
        auto &p = doc.pages[i];
        printf("      第%zu页: 图片%zu 文字%zu 笔迹%zu  Transform=%.2f  笔迹时长=%.0fms\n", i + 1,
               p.images.size(), p.texts.size(), p.strokes.size(), p.transform.sx,
               hht::page_duration_ms(doc, (int)i));
    }

    std::string fontPath = font ? font : hht::find_cjk_font();
    if (fontPath.empty()) fputs("[hht] 未找到中文字体，文字层将跳过\n", stderr);

    // ── 全局回放模式：笔迹书写 + 镜头运镜，共用一条压缩时间轴 ──
    if (frameAt >= 0.f || animStep > 0.f) {
        hht::Timeline tl = hht::build_timeline(doc);
        printf("[hht] 全局时间轴: %.0f ms  笔迹 %zu 笔  真实末笔 %.0f ms\n",
               tl.duration, tl.spans.size(), tl.realEnd);
        fflush(stdout);
        int rc = 0;
        int idx = 0;
        for (float t = (animStep > 0.f ? 0.f : frameAt); t <= tl.duration + 0.5f; t += (animStep > 0.f ? animStep : 1e9f)) {
            hht::Image im;
            if (!hht::render_frame(doc, tl, t, W, H, fontPath.c_str(), im, err)) {
                fprintf(stderr, "[hht] 帧渲染失败 t=%.0f: %s\n", t, err.c_str());
                rc = 1;
                break;
            }
            char path[1024];
            snprintf(path, sizeof(path), "%s/frame_%05d.png", outdir.c_str(), (int)t);
            if (!hht::write_png(path, im, err)) {
                fprintf(stderr, "[hht] 写 PNG 失败: %s\n", err.c_str());
                rc = 1;
                break;
            }
            printf("      -> %s  (t=%.0f ms)\n", path, t);
            fflush(stdout);
            idx++;
            if (animStep <= 0.f) break;
        }
        return rc;
    }

    int rc = 0;
    for (int i = 0; i < (int)doc.pages.size(); i++) {
        if (onlyPage >= 0 && i != onlyPage - 1) continue;
        hht::Image im;
        hht::Mat cam;
        if (useCam) cam = hht::view_from_camera(camO, camP, camS, doc.screenW, doc.screenH);
        if (!hht::render_page(doc, i, W, H, mode, fontPath.c_str(), im, err, tAt, useCam ? &cam : nullptr)) {
            fprintf(stderr, "[hht] 第%d页渲染失败: %s\n", i + 1, err.c_str());
            rc = 1;
            continue;
        }
        char path[1024];
        if (useCam) snprintf(path, sizeof(path), "%s/page_%02d_cam.png", outdir.c_str(), i + 1);
        else if (tAt >= 0) snprintf(path, sizeof(path), "%s/page_%02d_t%05d.png", outdir.c_str(), i + 1, (int)tAt);
        else snprintf(path, sizeof(path), "%s/page_%02d.png", outdir.c_str(), i + 1);
        if (!hht::write_png(path, im, err)) {
            fprintf(stderr, "[hht] 写 PNG 失败: %s\n", err.c_str());
            rc = 1;
            continue;
        }
        printf("      -> %s (%dx%d)\n", path, im.w, im.h);
    }
    return rc;
}
