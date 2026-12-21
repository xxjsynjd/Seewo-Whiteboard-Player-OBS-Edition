// obs_net_source.cpp —— OBS 源：网络投屏接收
//
// 在 OBS 里表现为「手机投屏（网络流）」源类型。
// 手机/平板把画面推过来（RTSP / RTMP / MJPEG / udp mpegts / 裸 H.264 over TCP），
// 插件自己收、自己出纹理，不经过任何厂商的 PC 客户端。
//
// 读帧放在独立线程，video_tick 只做纹理上传，避免卡 UI 线程。
#include <obs-module.h>
#include <graphics/graphics.h>
#include <util/platform.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "net_source.hpp"

#define NET_SRC_ID "net_mirror_source"
#define NET_SRC_NAME "手机投屏（网络流）"

struct net_src {
    obs_source_t *source = nullptr;
    std::string url;
    int w = 1280, h = 720, fps = 30;

    hht::NetStream stream;
    std::thread worker;
    std::atomic<bool> run{false};

    std::mutex mu;
    std::vector<uint8_t> front;   // 主线程消费的最新一帧
    std::vector<uint8_t> back;    // 读线程写入缓冲
    bool fresh = false;

    gs_texture_t *tex = nullptr;
    std::string err;
    std::atomic<int> got{0};
};

static void net_stop(net_src *s) {
    s->run = false;
    if (s->worker.joinable()) s->worker.join();
    s->stream.close();
}

static void net_start(net_src *s) {
    net_stop(s);
    std::lock_guard<std::mutex> lk(s->mu);
    s->front.clear();
    s->fresh = false;
    s->got = 0;
    s->err.clear();

    if (s->url.empty()) { s->err = "未填写流地址"; return; }
    if (!s->stream.open(s->url, s->w, s->h, s->fps)) {
        s->err = s->stream.last_error();
        blog(LOG_WARNING, "[net] 打开失败: %s", s->err.c_str());
        return;
    }
    blog(LOG_INFO, "[net] 已连接 %s (%dx%d)", s->url.c_str(), s->w, s->h);

    s->run = true;
    s->worker = std::thread([s]() {
        const size_t need = (size_t)s->w * (size_t)s->h * 4;
        while (s->run) {
            if (!s->stream.read_frame()) {
                std::lock_guard<std::mutex> lk(s->mu);
                s->err = s->stream.last_error();
                break;
            }
            std::lock_guard<std::mutex> lk(s->mu);
            s->back.assign(s->stream.rgba(), s->stream.rgba() + need);
            s->front.swap(s->back);
            s->fresh = true;
            s->got++;
        }
        s->run = false;
    });
}

static const char *net_get_name(void *) { return NET_SRC_NAME; }

static void *net_create(obs_data_t *settings, obs_source_t *source) {
    net_src *s = new net_src();
    s->source = source;
    const char *u = obs_data_get_string(settings, "url");
    s->url = u ? u : "";
    s->w = (int)obs_data_get_int(settings, "width");
    s->h = (int)obs_data_get_int(settings, "height");
    s->fps = (int)obs_data_get_int(settings, "fps");
    if (s->w <= 0) s->w = 1280;
    if (s->h <= 0) s->h = 720;
    if (s->fps <= 0) s->fps = 30;
    net_start(s);
    return s;
}

static void net_destroy(void *data) {
    net_src *s = (net_src *)data;
    net_stop(s);
    if (s->tex) {
        obs_enter_graphics();
        gs_texture_destroy(s->tex);
        obs_leave_graphics();
        s->tex = nullptr;
    }
    delete s;
}

static void net_update(void *data, obs_data_t *settings) {
    net_src *s = (net_src *)data;
    const char *u = obs_data_get_string(settings, "url");
    std::string nu = u ? u : "";
    int nw = (int)obs_data_get_int(settings, "width");
    int nh = (int)obs_data_get_int(settings, "height");
    int nf = (int)obs_data_get_int(settings, "fps");
    if (nw <= 0) nw = 1280;
    if (nh <= 0) nh = 720;
    if (nf <= 0) nf = 30;

    if (nu == s->url && nw == s->w && nh == s->h && nf == s->fps) return;

    s->url = nu;
    s->w = nw;
    s->h = nh;
    s->fps = nf;
    if (s->tex) {
        obs_enter_graphics();
        gs_texture_destroy(s->tex);
        obs_leave_graphics();
        s->tex = nullptr;
    }
    net_start(s);
}

static uint32_t net_width(void *data) { return (uint32_t)((net_src *)data)->w; }
static uint32_t net_height(void *data) { return (uint32_t)((net_src *)data)->h; }

static void net_tick(void *data, float) {
    net_src *s = (net_src *)data;
    bool fresh = false;
    {
        std::lock_guard<std::mutex> lk(s->mu);
        if (s->fresh) { fresh = true; s->fresh = false; }
    }
    if (!fresh || s->front.empty()) return;

    obs_enter_graphics();
    if (!s->tex) {
        const uint8_t *d = s->front.data();
        // 必须带 GS_DYNAMIC：否则 obs-opengl 的 gs_texture_set_image 内部走
        // gs_texture_map 会失败（GL 后端只允许 dynamic 纹理直接映射写）
        s->tex = gs_texture_create((uint32_t)s->w, (uint32_t)s->h, GS_RGBA, 1, &d, GS_DYNAMIC);
    } else {
        gs_texture_set_image(s->tex, s->front.data(), (uint32_t)s->w * 4, false);
    }
    obs_leave_graphics();
}

static void net_render(void *data, gs_effect_t *) {
    net_src *s = (net_src *)data;
    if (!s->tex) return;
    gs_effect_t *e = obs_get_base_effect(OBS_EFFECT_DEFAULT);
    gs_eparam_t *img = gs_effect_get_param_by_name(e, "image");
    gs_effect_set_texture(img, s->tex);
    while (gs_effect_loop(e, "Draw")) gs_draw_sprite(s->tex, 0, 0, 0);
}

static bool on_net_reconnect(obs_properties_t *, obs_property_t *, void *data) {
    net_start((net_src *)data);
    return true;
}

static obs_properties_t *net_properties(void *data) {
    obs_properties_t *p = obs_properties_create();
    obs_properties_add_text(p, "url", "流地址（udp:// tcp:// http:// rtmp:// rtsp://）",
                            OBS_TEXT_DEFAULT);
    obs_properties_add_int(p, "width", "接收分辨率 宽", 160, 3840, 2);
    obs_properties_add_int(p, "height", "接收分辨率 高", 120, 2160, 2);
    obs_properties_add_int(p, "fps", "帧率上限", 1, 60, 1);
    obs_properties_add_button(p, "reconnect", "重新连接", on_net_reconnect);

    net_src *s = (net_src *)data;
    std::string info;
    info += "支持：udp://0.0.0.0:9999  ·  tcp://0.0.0.0:9999?listen=1\n";
    info += "      http://手机IP:8080/video（MJPEG） · rtmp:// · rtsp://\n";
    info += "需要本机装有 ffmpeg。\n";
    if (s) {
        info += "状态：";
        info += s->run ? "已连接" : "未连接";
        info += "，已收 ";
        info += std::to_string((int)s->got);
        info += " 帧";
        if (!s->err.empty()) { info += "\n错误："; info += s->err; }
    }
    obs_properties_add_text(p, "info", info.c_str(), OBS_TEXT_INFO);
    return p;
}

static void net_defaults(obs_data_t *settings) {
    obs_data_set_default_string(settings, "url", "udp://0.0.0.0:9999");
    obs_data_set_default_int(settings, "width", 1280);
    obs_data_set_default_int(settings, "height", 720);
    obs_data_set_default_int(settings, "fps", 30);
}

// 由 obs_hht_source.cpp 的 obs_module_load 调用
void net_register_source(void) {
    obs_source_info info = {};
    info.id = NET_SRC_ID;
    info.icon_type = OBS_ICON_TYPE_WINDOW_CAPTURE;  // 投屏源：窗口采集图标
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW;
    info.get_name = net_get_name;
    info.create = net_create;
    info.destroy = net_destroy;
    info.update = net_update;
    info.get_defaults = net_defaults;
    info.get_properties = net_properties;
    info.get_width = net_width;
    info.get_height = net_height;
    info.video_tick = net_tick;
    info.video_render = net_render;
    obs_register_source(&info);
    blog(LOG_INFO, "[net] 手机投屏（网络流）源已注册");
}
