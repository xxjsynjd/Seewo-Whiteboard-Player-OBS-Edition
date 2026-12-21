// enbx_anim.hpp —— 希沃白板课件（.enbx）的页面转场与对象动画
//
// 数据实测位置（都在这两处，不在 Board.xml 里）：
//   Slides/Slide_N.xml 根级  <TransitionKey>Fade</TransitionKey>
//   Slides/Slide_N.xml 元素下 <Animations><Animation>…</Animation></Animations>
//   Slides/Slide_N.xml 根级  <AnimationOrders><Item>动画Id</Item>…</AnimationOrders>
//
// Animation 字段：
//   Type(FadeIn/TranslateIn/ScaleIn/RotationIn/RotationFadeIn/RandomizedLinesInEffect/…)
//   Category(Appearance/Emphasis/Exit)  Trigger(Click/Before/After)
//   Duration/Delay（微秒）  Start/End（alpha 或角度）  Orientation/Path/Center/StartSize/EndSize/Direction
//
// Trigger 语义（放映时）：Click=点一下才播，Before=与上一动画同时，After=上一动画之后自动接。
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace hht {

// 页面转场。值直接对应需求，不认识的统一落到 Fade
enum TransKind {
    TRANS_NONE = 0,
    TRANS_FADE,
    TRANS_SLIDE_LEFT,   // 新页从右推入，旧页左移
    TRANS_SLIDE_RIGHT,
    TRANS_SLIDE_UP,
    TRANS_SLIDE_DOWN,
    TRANS_DISSOLVE,     // 随机格点溶解
    TRANS_OTHER,
};

struct AnimKey {
    std::string type;
    std::string id;
    int number = 0;
    int trigger = 0;      // 0=Click 1=Before(同时) 2=After(之后)
    float dur_ms = 500.f;
    float delay_ms = 0.f;
    float v0 = 0.f, v1 = 1.f;   // alpha 或角度（RotationIn 用角度）
    std::string orient;         // TranslateIn 的方向
    std::string direction;      // RandomizedLines 的行/列
    float cx = 0.f, cy = 0.f;   // ScaleIn / Rotation 的中心（页坐标）
    float s0x = 0.f, s0y = 0.f, s1x = 1.f, s1y = 1.f;
    float tx = 0.f, ty = 0.f;   // TranslateIn 的起始偏移（页坐标）
    bool known = false;         // 是不是本插件能演的类型
};

struct AnimPatch {
    float x = 0, y = 0, w = 0, h = 0;  // 元素矩形（1280x720 坐标系）
    int order = 0;                     // AnimationOrders 里的序号
    std::vector<AnimKey> keys;         // 同一元素上的多条动画，按播放顺序
};

struct PageAnim {
    int trans = TRANS_NONE;
    uint32_t bg = 0xFFFFFFFFu;  // 页面底色（RGBA），用来在被动画元素的位置先铺底色
    std::vector<AnimPatch> patches;
};

// 读 .enbx 的每页转场与对象动画；页数与整页图一致。
// 解析不出动画的页会得到 patches 为空，不影响静态播放。
bool load_enbx_anim(const char *path, std::vector<PageAnim> &out, std::string &err);

}  // namespace hht
