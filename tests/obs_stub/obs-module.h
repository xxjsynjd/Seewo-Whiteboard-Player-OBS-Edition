// obs-module.h —— 仅用于语法/类型检查的 libobs 最小桩，不参与实际运行。
// 目的：在没有 libobs 开发包的机器上也能编译 plugin 层，提前抓出拼写与类型错误。
#pragma once

#include <cstdint>
#include <cstddef>

typedef struct obs_source obs_source_t;
typedef struct obs_data obs_data_t;
typedef struct obs_properties obs_properties_t;
typedef struct obs_property obs_property_t;
typedef struct obs_hotkey obs_hotkey_t;
typedef int obs_hotkey_id;

#define OBS_INVALID_HOTKEY_ID (-1)

enum obs_source_type { OBS_SOURCE_TYPE_INPUT = 0, OBS_SOURCE_TYPE_FILTER, OBS_SOURCE_TYPE_TRANSITION };
enum {
    OBS_SOURCE_VIDEO = (1 << 0),
    OBS_SOURCE_AUDIO = (1 << 1),
    OBS_SOURCE_CUSTOM_DRAW = (1 << 3),
    OBS_SOURCE_INTERACTION = (1 << 5),
    OBS_SOURCE_SRGB = (1 << 6),
};
enum obs_path_type { OBS_PATH_FILE, OBS_PATH_DIRECTORY };
enum obs_combo_type { OBS_COMBO_TYPE_INVALID, OBS_COMBO_TYPE_EDITABLE, OBS_COMBO_TYPE_LIST };
enum obs_combo_format { OBS_COMBO_FORMAT_INVALID, OBS_COMBO_FORMAT_INT, OBS_COMBO_FORMAT_FLOAT, OBS_COMBO_FORMAT_STRING };
enum obs_text_type { OBS_TEXT_DEFAULT, OBS_TEXT_PASSWORD, OBS_TEXT_MULTILINE, OBS_TEXT_INFO };

struct vec4 {
    float x, y, z, w;
};
static inline void vec4_set(struct vec4 *dst, float x, float y, float z, float w) {
    dst->x = x; dst->y = y; dst->z = z; dst->w = w;
}

enum obs_mouse_button_type { MOUSE_LEFT, MOUSE_MIDDLE, MOUSE_RIGHT };
struct obs_mouse_event {
    uint32_t modifiers;
    int32_t x;
    int32_t y;
};
struct obs_key_event {
    uint32_t modifiers;
    char *text;
    uint32_t native_modifiers;
    uint32_t native_scancode;
    uint32_t native_vkey;
};
enum obs_speakers {
    SPEAKERS_UNKNOWN = 0,
    SPEAKERS_MONO = 1,
    SPEAKERS_STEREO = 2,
    SPEAKERS_2POINT1 = 3,
    SPEAKERS_4POINT0 = 4,
    SPEAKERS_4POINT1 = 5,
    SPEAKERS_5POINT1 = 6,
};
enum obs_audio_format {
    AUDIO_FORMAT_UNKNOWN = 0,
    AUDIO_FORMAT_U8BIT,
    AUDIO_FORMAT_16BIT,
    AUDIO_FORMAT_32BIT,
    AUDIO_FORMAT_FLOAT,
    AUDIO_FORMAT_U8BIT_PLANAR,
    AUDIO_FORMAT_16BIT_PLANAR,
    AUDIO_FORMAT_32BIT_PLANAR,
    AUDIO_FORMAT_FLOAT_PLANAR,
};

#define MAX_AV_PLANES 8
struct obs_source_audio {
    const uint8_t *data[MAX_AV_PLANES];
    uint32_t frames;
    enum obs_speakers speakers;
    uint32_t samples_per_sec;
    enum obs_audio_format format;
    uint64_t timestamp;
};

struct audio_data {
    uint8_t *data[MAX_AV_PLANES];
    uint32_t frames;
    uint64_t timestamp;
};
struct obs_source_audio_mix {
    struct audio_data output[MAX_AV_PLANES];
};

void obs_source_output_audio(obs_source_t *source, const struct obs_source_audio *audio);

enum obs_log_level { LOG_ERROR = 100, LOG_WARNING = 200, LOG_INFO = 300, LOG_DEBUG = 400 };
void blog(int level, const char *format, ...);

enum obs_icon_type {
    OBS_ICON_TYPE_UNKNOWN,
    OBS_ICON_TYPE_IMAGE,
    OBS_ICON_TYPE_COLOR,
    OBS_ICON_TYPE_SLIDESHOW,
    OBS_ICON_TYPE_AUDIO_INPUT,
    OBS_ICON_TYPE_AUDIO_OUTPUT,
    OBS_ICON_TYPE_DESKTOP_CAPTURE,
    OBS_ICON_TYPE_WINDOW_CAPTURE,
    OBS_ICON_TYPE_GAME_CAPTURE,
    OBS_ICON_TYPE_CAMERA,
    OBS_ICON_TYPE_TEXT,
    OBS_ICON_TYPE_MEDIA,
    OBS_ICON_TYPE_BROWSER,
    OBS_ICON_TYPE_CUSTOM,
    OBS_ICON_TYPE_PROCESS_AUDIO_OUTPUT,
};

struct obs_source_info {
    const char *id;
    enum obs_icon_type icon_type;
    enum obs_source_type type;
    uint32_t output_flags;
    const char *(*get_name)(void *type_data);
    void *(*create)(obs_data_t *settings, obs_source_t *source);
    void (*destroy)(void *data);
    void (*update)(void *data, obs_data_t *settings);
    void (*get_defaults)(obs_data_t *settings);
    obs_properties_t *(*get_properties)(void *data);
    uint32_t (*get_width)(void *data);
    uint32_t (*get_height)(void *data);
    void (*video_render)(void *data, struct gs_effect *effect);
    void (*video_tick)(void *data, float seconds);
    bool (*audio_render)(void *data, uint64_t *ts_out, struct obs_source_audio_mix *audio_output,
                         uint32_t mixers, size_t channels, size_t sample_rate);
    void (*mouse_click)(void *data, const struct obs_mouse_event *event, int32_t type, bool mouse_up,
                        uint32_t click_count);
    void (*mouse_move)(void *data, const struct obs_mouse_event *event, bool mouse_leave);
    void (*mouse_wheel)(void *data, const struct obs_mouse_event *event, int x_delta, int y_delta);
    void (*focus)(void *data, bool focus);
    void (*key_click)(void *data, const struct obs_key_event *event, bool key_up);
};
void obs_register_source(const struct obs_source_info *info);

typedef void (*obs_hotkey_func)(void *data, obs_hotkey_id id, obs_hotkey_t *key, bool pressed);
obs_hotkey_id obs_hotkey_register_source(obs_source_t *source, const char *name,
                                         const char *description, obs_hotkey_func func, void *data);
void obs_hotkey_unregister(obs_hotkey_id id);

const char *obs_data_get_string(obs_data_t *data, const char *name);
long long obs_data_get_int(obs_data_t *data, const char *name);
void obs_data_set_default_string(obs_data_t *data, const char *name, const char *val);
void obs_data_set_default_int(obs_data_t *data, const char *name, long long val);
void obs_data_set_int(obs_data_t *data, const char *name, long long val);
obs_data_t *obs_source_get_settings(obs_source_t *source);
void obs_data_release(obs_data_t *data);

obs_properties_t *obs_properties_create(void);
void obs_properties_add_path(obs_properties_t *props, const char *name, const char *desc,
                             enum obs_path_type type, const char *filter, const char *default_path);
obs_property_t *obs_properties_add_list(obs_properties_t *props, const char *name, const char *desc,
                                        enum obs_combo_type type, enum obs_combo_format format);
obs_property_t *obs_properties_add_int(obs_properties_t *props, const char *name, const char *desc,
                                       int min, int max, int step);
obs_property_t *obs_properties_add_text(obs_properties_t *props, const char *name, const char *desc,
                                        enum obs_text_type type);
obs_property_t *obs_properties_add_button(obs_properties_t *props, const char *name, const char *text,
                                          bool (*callback)(obs_properties_t *, obs_property_t *, void *));
void obs_property_list_add_int(obs_property_t *p, const char *name, long long val);

#define OBS_DECLARE_MODULE() \
    extern "C" bool obs_module_load(void);

// ── 额外桩 ──
bool obs_data_get_bool(obs_data_t *data, const char *name);
void obs_data_set_default_bool(obs_data_t *settings, const char *name, bool value);
obs_property_t *obs_properties_add_bool(obs_properties_t *props, const char *name, const char *desc);
