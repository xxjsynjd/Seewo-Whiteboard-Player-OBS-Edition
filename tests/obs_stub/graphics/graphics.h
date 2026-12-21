// graphics.h —— libobs 图形 API 最小桩（仅语法检查用）
#pragma once
#include <cstdint>
#include <cstddef>

typedef struct gs_texture gs_texture_t;
typedef struct gs_effect gs_effect_t;
typedef struct gs_eparam gs_eparam_t;

enum gs_color_format { GS_RGBA = 0, GS_BGRA, GS_RGBA32F };

// 纹理创建标志（真实值：GS_DYNAMIC = 1<<0）
#ifndef GS_DYNAMIC
#define GS_DYNAMIC (1u << 0)
#endif
#ifndef GS_BUILD_MIPMAPS
#define GS_BUILD_MIPMAPS (1u << 1)
#endif
enum obs_base_effect {
    OBS_EFFECT_DEFAULT = 0,
    OBS_EFFECT_OPAQUE,
    OBS_EFFECT_PREMULTIPLIED_ALPHA,
    OBS_EFFECT_SOLID,
    OBS_EFFECT_COUNT
};

void obs_enter_graphics(void);
void obs_leave_graphics(void);
gs_texture_t *gs_texture_create(uint32_t width, uint32_t height, enum gs_color_format format,
                               uint32_t levels, const uint8_t **data, uint32_t flags);
void gs_texture_destroy(gs_texture_t *tex);
void gs_texture_set_image(gs_texture_t *tex, const uint8_t *data, uint32_t linesize, bool invert);
gs_effect_t *obs_get_base_effect(enum obs_base_effect type);
gs_eparam_t *gs_effect_get_param_by_name(gs_effect_t *effect, const char *name);
void gs_effect_set_texture(gs_eparam_t *param, gs_texture_t *tex);
void gs_effect_set_vec4(gs_eparam_t *param, const void *val);
bool gs_effect_loop(gs_effect_t *effect, const char *tech_name);
void gs_draw_sprite(gs_texture_t *tex, uint32_t flip, uint32_t width, uint32_t height);
void gs_draw_sprite_subregion(gs_texture_t *tex, uint32_t flip, uint32_t x, uint32_t y, uint32_t cx, uint32_t cy);

// ── 额外桩（回放分层合成需要矩阵操作）──
void gs_matrix_push(void);
void gs_matrix_pop(void);
void gs_matrix_translate3f(float x, float y, float z);
void gs_matrix_scale3f(float x, float y, float z);
void gs_matrix_identity(void);
