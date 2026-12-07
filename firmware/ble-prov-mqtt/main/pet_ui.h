#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "sensor_env.h"

#define PET_MOOD_COUNT 21

typedef enum {
    PET_PAGE_FACE    = 0,  /* 21 种表情 / 赛博朋克模式 */
    PET_PAGE_CLIMATE = 1,  /* 赛博时钟 + 实时温湿度 / AQI / eCO2 / TVOC */
} pet_page_t;

typedef enum {
    PET_POKE_SURPRISED = 0,
    PET_POKE_DIZZY     = 1,
    PET_POKE_LOVE      = 2,
} pet_poke_t;

typedef enum {
    PET_VOICE_IDLE      = 0,
    PET_VOICE_LISTENING = 1,
    PET_VOICE_THINKING  = 2,
    PET_VOICE_SPEAKING  = 3,
} pet_voice_state_t;

/* 设备运行时状态，由 main.c 定期同步给屏幕层 */
typedef struct {
    bool power;
    int brightness;        /* 5..100 */
    int page;              /* 0=face, 1=climate */
    int face;              /* -1=自动跟随气候, 0..20=固定表情/赛博模式 */
    int ota_progress;      /* -1=非升级, 0..100=进度 */
    bool ble_prov_active;  /* true=正在 BLE 配网 */
    bool mqtt_online;
    bool wifi_connected;
    char dev_id[12];
    char prov_stage[32];   /* 如 "WAITING BLE..." / "CONNECTING..." */
    sensor_env_t env;
} pet_ui_status_t;

/* 本地触摸板改动 power/page/face 时回调 main.c 立即上报 MQTT state */
typedef void (*pet_ui_change_cb_t)(bool power, int page, int face);
/* 长按触摸板按住说话回调（talking=true 开始录音，false 松手发送） */
typedef enum { VOICE_TOUCH_DOWN, VOICE_TOUCH_HOLD, VOICE_TOUCH_CANCEL, VOICE_TOUCH_RELEASE } pet_voice_event_t;
typedef void (*pet_voice_cb_t)(pet_voice_event_t event);

void pet_ui_init(pet_ui_change_cb_t on_change);
void pet_ui_set_voice_cb(pet_voice_cb_t cb);
void pet_ui_set_voice_state(pet_voice_state_t st);
void pet_ui_sync_status(const pet_ui_status_t *st);
void pet_ui_poke(pet_poke_t poke);
void pet_ui_toggle_auto_show(void);
void pet_ui_poll_touch(int64_t now_ms);
int  pet_ui_get_active_face(void);
