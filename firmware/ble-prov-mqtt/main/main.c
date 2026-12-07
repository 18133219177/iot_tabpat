/*
 * 第 3 周：BLE 配网 + Wi-Fi + MQTT（合并版）
 *
 * 链路：手机 BLE 写 SSID/密码 → 设备存 NVS → 连 Wi-Fi → 连 MQTT → 每 2 秒上报
 *
 * BLE
 *   广播名：ESP32-PROV
 *   服务 0xFFF0：0xFFF1 WRITE（命令） / 0xFFF2 NOTIFY（回复）
 *   协议：S:<ssid> | P:<pass> | C（提交连接） | R（清除凭据重启）
 *   回复：OK / ERR:xxx / CONNECTING / CONNECTED <ip>
 *
 * 行为
 *   开机读 NVS：有凭据 → 直接连 Wi-Fi + MQTT（不开 BLE）
 *                没凭据 → 广播 ESP32-PROV，等手机配网
 *   配网成功 → 存 NVS、停广播、连 Wi-Fi、连 MQTT
 *   BOOT 短按 → 切换灯模式；长按 5 秒 → 清凭据重启（回到配网态）
 */

#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include <math.h>

#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/gpio.h"
#include "driver/rmt_tx.h"
#include "driver/rmt_encoder.h"
#include "esp_chip_info.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_ota_ops.h"
#include "esp_http_client.h"
#include "esp_partition.h"
#include "esp_app_desc.h"
#include "mqtt_client.h"
#include "esp_netif_sntp.h"
#include <time.h>
#include "cJSON.h"
#include "mbedtls/sha256.h"
#include "mbedtls/ecdsa.h"
#include "mbedtls/ecp.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "sensor_env.h"
#include "pet_ui.h"
#include "audio_io.h"
#include "tts_audio.h"
#include "mic_audio.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_gap_ble_api.h"
#include "esp_gatts_api.h"
#include "esp_gatt_common_api.h"

#define TAG "PROV"
#define NVS_NS "prov"

#define BTN   GPIO_NUM_0

/* 板载 WS2812 RGB 灯珠（单线 RMT 驱动）；外接 GPIO4/5/6 三色灯已不再使用 */
#define WS2812_GPIO      48
#define WS2812_LEVEL     48     /* 0~255，常亮亮度，太大刺眼 */
#define TICK_MS          10
#define RENDER_MS        50     /* 灯珠刷新周期（WS2812 每帧都要整串重发） */
#define BREATH_PERIOD_MS 1200

#define LONG_PRESS_MS 5000
#define SHORT_PRESS_MS 800

/* ---------------- 状态 ---------------- */

static char s_ssid[33];
static char s_pass[65];
static char s_pending_ssid[33];
static char s_pending_pass[65];

static bool s_provisioned = false;   /* 已有凭据（不需要再广播） */
static bool s_ble_started = false;

static esp_gatt_if_t s_gatts_if = 0;
static uint16_t s_conn_id = 0;
static bool s_connected = false;   /* conn_id 从 0 开始，不能用 0 判定"未连接" */
static uint16_t s_handles[8];

static volatile int s_mode = 0;
static volatile int64_t s_mode_start = 0;
/* mode 4 = 自定义颜色，值来自 App 下发的 #RRGGBB */
static volatile int s_custom_r = 0;
static volatile int s_custom_g = 0;
static volatile int s_custom_b = 0;
/* 环境联动当前映射颜色（mode=5 时由传感器数据决定，上报用） */
static volatile int s_env_r = 52;
static volatile int s_env_g = 199;
static volatile int s_env_b = 89;

/* 屏幕与电源软开关（纳入设备影子：desired / state） */
static volatile bool s_power = true;
static volatile int s_page = PET_PAGE_FACE;       /* 0=表情/赛博, 1=赛博气候时钟 */
static volatile int s_face_cfg = -1;              /* -1=自动跟随气候, 0..20=固定模式 */
static volatile bool s_wifi_connected = false;
static char s_prov_stage[32] = "WAITING APP...";

/* 传感器读数（AHT21 + ENS160，来自后台 sensor_env 任务快照） */
static volatile float s_temp = 0.0f;
static volatile float s_humidity = 0.0f;
static volatile uint16_t s_tvoc = 0;
static volatile uint16_t s_eco2 = 0;
static volatile uint8_t s_aqi = 0;
/* 全局亮度 0-100（B: 命令直接设置；led_write 里换算成 0~255） */
static volatile int s_level_pct = 30;
/* 喇叭音量 0-100（vol 影子字段 + NVS 持久化；3.3V 供电建议 ≤ 65%） */
static volatile int s_volume = 35;
/* 定时任务（③）：每天 s_sched_hour:s_sched_minute 执行 mode+bright；hour=-1 表示未设置 */
static volatile int s_sched_mode = 0;
static volatile int s_sched_bright = 30;
static volatile int s_sched_hour = -1;
static volatile int s_sched_minute = 0;
static volatile int s_sched_last_yday = -1;

static void sched_save(void);
static void sched_load(void);
static void vol_save(int pct);
static void vol_load(void);

static char s_dev_id[8] = "000000";
static char s_topic_state[48];
static char s_topic_cmd[48];
static char s_topic_ota[48];
static char s_topic_desired[48];
static char s_ota_url[256];
static char s_ota_sig[256];

static void ota_task(void *arg);
static esp_mqtt_client_handle_t s_mqtt = NULL;
static esp_timer_handle_t s_reconnect_timer = NULL;
static volatile bool s_mqtt_connected = false;
static bool s_mqtt_started = false;

/* 命令改动后立刻上报一次，不等 2 秒周期（App 的回执延迟主要来自这里） */
static volatile bool s_pub_now = false;

/* 已应用的最大 desired version（App 端毫秒时间戳）；用于忽略旧/乱序/重复的 desired */
static volatile int64_t s_applied_version = 0;

/* OTA 下载进度（0~100），-1 表示不在升级；升级期间 state 会带上它 */
static volatile int s_ota_progress = -1;

/* Wi-Fi 连续失败计数：达到 3 次主动把 reason 推给 App */
static int s_fail_count = 0;

void prov_notify(const char *msg);

/* ---------------- LED ---------------- */

static rmt_channel_handle_t s_rmt = NULL;
static rmt_encoder_handle_t s_encoder = NULL;

/*
 * WS2812 时序（T0H=0.3us, T0L=0.9us, T1H=0.9us, T1L=0.3us）
 * RMT 分辨率 10MHz → 1 tick = 0.1us，所以 0.3us=3 tick，0.9us=9 tick。
 * 每颗灯 24 bit，顺序是 G-R-B，高位先发。
 */
static void led_init(void)
{
    rmt_tx_channel_config_t tx_cfg = {
        .gpio_num = WS2812_GPIO,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10 * 1000 * 1000,
        .mem_block_symbols = 64,
        .trans_queue_depth = 4,
    };
    ESP_ERROR_CHECK(rmt_new_tx_channel(&tx_cfg, &s_rmt));

    rmt_bytes_encoder_config_t bytes_cfg = {
        .bit0 = { .level0 = 1, .duration0 = 3, .level1 = 0, .duration1 = 9 },
        .bit1 = { .level0 = 1, .duration0 = 9, .level1 = 0, .duration1 = 3 },
        .flags = { .msb_first = 1 },
    };
    ESP_ERROR_CHECK(rmt_new_bytes_encoder(&bytes_cfg, &s_encoder));
    ESP_ERROR_CHECK(rmt_enable(s_rmt));

    ESP_LOGI(TAG, "ws2812 on GPIO%d (rmt)", WS2812_GPIO);
    // 上电先灭灯，避免沿用上电随机的灯珠状态
    uint8_t off[3] = { 0, 0, 0 };
    rmt_transmit_config_t tx = { .loop_count = 0 };
    rmt_transmit(s_rmt, s_encoder, off, sizeof(off), &tx);
    rmt_tx_wait_all_done(s_rmt, 100);
}

/** 写一颗灯珠：WS2812 每次都要整串重发，没有"只改一个通道"的说法 */
static void led_write(int r, int g, int b)
{
    if (!s_rmt) return;
    if (r < 0) r = 0;
    if (r > 255) r = 255;
    if (g < 0) g = 0;
    if (g > 255) g = 255;
    if (b < 0) b = 0;
    if (b > 255) b = 255;
    /* 全局亮度：所有模式、所有自定义颜色都过这一层 */
    int lv = s_level_pct * 255 / 100;
    r = r * lv / 255;
    g = g * lv / 255;
    b = b * lv / 255;
    uint8_t grb[3] = { (uint8_t)g, (uint8_t)r, (uint8_t)b };
    rmt_transmit_config_t tx = { .loop_count = 0 };
    rmt_transmit(s_rmt, s_encoder, grb, sizeof(grb), &tx);
    rmt_tx_wait_all_done(s_rmt, 100);
}

static void all_off(void)
{
    led_write(0, 0, 0);
}

static int triangle(int64_t elapsed_ms, int period_ms)
{
    int p = (int)(elapsed_ms % period_ms);
    int half = period_ms / 2;
    return (p < half) ? (p * 255 / half) : ((period_ms - p) * 255 / half);
}

/* 呼吸：指定颜色做三角波亮度渐变 */
static void led_breathe_color(int r, int g, int b, int64_t now)
{
    int wave = triangle(now - s_mode_start, BREATH_PERIOD_MS);
    led_write(r * wave / 255, g * wave / 255, b * wave / 255);
}

/* 脉冲：快速亮暗闪烁（警告类） */
static void led_pulse_color(int r, int g, int b, int64_t now)
{
    int e = (int)(now - s_mode_start);
    int duty = ((e / 400) % 2) ? 255 : 40;
    led_write(r * duty / 255, g * duty / 255, b * duty / 255);
}

static void led_set_mode(int m)
{
    s_mode = m % 4;
    s_mode_start = esp_timer_get_time() / 1000;
    s_pub_now = true;
    all_off();
    ESP_LOGI(TAG, "mode -> %d", s_mode);
}

/**
 * 解析 "#RRGGBB" 并切到自定义颜色。BLE 配网通道和 MQTT 命令通道共用这一份。
 * 返回 true 表示识别并应用成功。
 */
static bool apply_custom_color(const char *buf, int len)
{
    if (len < 7 || buf[0] != '#') return false;
    int r = 0, g = 0, b = 0;
    if (sscanf(buf + 1, "%2x%2x%2x", &r, &g, &b) != 3) return false;
    s_custom_r = r & 0xFF;
    s_custom_g = g & 0xFF;
    s_custom_b = b & 0xFF;
    s_mode = 4;
    s_mode_start = esp_timer_get_time() / 1000;
    s_pub_now = true;
    ESP_LOGI(TAG, "custom color #%02X%02X%02X", s_custom_r, s_custom_g, s_custom_b);
    return true;
}

/**
 * 控制类命令统一入口：BLE 配网通道和 MQTT 命令通道共用一份，
 * 避免"同一条命令两个入口只改了一个"的坑。
 *   '0'~'3'     固定模式
 *   #RRGGBB     自定义颜色
 *   B:<0-100>   亮度
 */
static bool apply_control_cmd(const char *buf, int len)
{
    if (len <= 0) return false;
    if (buf[0] >= '0' && buf[0] <= '3') {
        led_set_mode(buf[0] - '0');
        return true;
    }
    if (apply_custom_color(buf, len)) {
        return true;
    }
    if (len >= 3 && buf[0] == 'B' && buf[1] == ':') {
        int pct = atoi(buf + 2);
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        s_level_pct = pct;
        s_pub_now = true;
        ESP_LOGI(TAG, "brightness -> %d%%", pct);
        return true;
    }
    if (len >= 3 && buf[0] == 'V' && buf[1] == ':') {
        int pct = atoi(buf + 2);
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        s_volume = pct;
        audio_set_volume(pct);
        vol_save(pct);
        if (s_power && pct > 0) audio_play_sfx(AUDIO_SFX_TAP);
        s_pub_now = true;
        ESP_LOGI(TAG, "volume -> %d%%", pct);
        return true;
    }
    if (len >= 3 && buf[0] == 'T' && buf[1] == ':') {
        /* 定时任务：T:<mode>,<bright>,<HH:MM>，每天到点执行 */
        int m = 0, b = 30, hh = -1, mm = 0;
        if (sscanf(buf + 2, "%d,%d,%d:%d", &m, &b, &hh, &mm) >= 4 && hh >= 0 && hh <= 23 && mm >= 0 && mm <= 59) {
            s_sched_mode = m;
            s_sched_bright = b;
            s_sched_hour = hh;
            s_sched_minute = mm;
            sched_save();
            ESP_LOGI(TAG, "schedule set: mode=%d bright=%d%% at %02d:%02d", m, b, hh, mm);
            return true;
        }
        return false;
    }
    if (len >= 3 && buf[0] == 'K' && buf[1] == ':') {
        /* 远程互动彩蛋：K:whoa / K:dizzy / K:love / K:auto */
        if (strncmp(buf + 2, "whoa", 4) == 0)      pet_ui_poke(PET_POKE_SURPRISED);
        else if (strncmp(buf + 2, "dizzy", 5) == 0) pet_ui_poke(PET_POKE_DIZZY);
        else if (strncmp(buf + 2, "love", 4) == 0)  pet_ui_poke(PET_POKE_LOVE);
        else if (strncmp(buf + 2, "auto", 4) == 0)  pet_ui_toggle_auto_show();
        else return false;
        return true;
    }
    return false;
}

static void led_render(int64_t now)
{
    if (!s_power) {
        all_off();
        return;
    }
    switch (s_mode) {
    case 0: led_write(255, 0, 0); break;               /* 红 */
    case 1: led_write(0, 255, 0); break;               /* 绿 */
    case 2: led_write(255, 255, 0); break;             /* 黄 */
    case 4: led_write(s_custom_r, s_custom_g, s_custom_b); break; /* 自定义 */
    case 5: {
        /* 环境联动：优先级 AQI > 湿度 > 温度 */
        if (s_aqi >= 3) {
            s_env_r = 255; s_env_g = 59; s_env_b = 48;
            led_pulse_color(s_env_r, s_env_g, s_env_b, now);
        } else if (s_humidity > 75.0f) {
            s_env_r = 191; s_env_g = 90; s_env_b = 242;
            led_pulse_color(s_env_r, s_env_g, s_env_b, now);
        } else if (s_humidity < 30.0f) {
            s_env_r = 255; s_env_g = 149; s_env_b = 0;
            led_pulse_color(s_env_r, s_env_g, s_env_b, now);
        } else if (s_temp < 18.0f) {
            s_env_r = 90; s_env_g = 200; s_env_b = 250;
            led_breathe_color(s_env_r, s_env_g, s_env_b, now);
        } else if (s_temp > 28.0f) {
            s_env_r = 255; s_env_g = 107; s_env_b = 53;
            led_breathe_color(s_env_r, s_env_g, s_env_b, now);
        } else {
            s_env_r = 52; s_env_g = 199; s_env_b = 89;
            led_write(s_env_r, s_env_g, s_env_b);
        }
        break;
    }
    default: {
        int64_t e = now - s_mode_start;
        int seg = (int)((e / BREATH_PERIOD_MS) % 3);
        int b = triangle(e, BREATH_PERIOD_MS);
        led_write(seg == 0 ? b : 0, seg == 1 ? b : 0, seg == 2 ? b : 0);
        break;
    }
    }
}

/* ---------------- NVS ---------------- */

static bool creds_load(char *ssid, size_t slen, char *pass, size_t plen)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return false;
    size_t l1 = slen, l2 = plen;
    bool ok = (nvs_get_str(h, "ssid", ssid, &l1) == ESP_OK) &&
              (nvs_get_str(h, "pass", pass, &l2) == ESP_OK);
    nvs_close(h);
    return ok && ssid[0] != 0;
}

static void creds_save(const char *ssid, const char *pass)
{
    nvs_handle_t h;
    ESP_ERROR_CHECK(nvs_open(NVS_NS, NVS_READWRITE, &h));
    nvs_set_str(h, "ssid", ssid);
    nvs_set_str(h, "pass", pass);
    nvs_commit(h);
    nvs_close(h);
    ESP_LOGI(TAG, "creds saved to NVS");
}

static void creds_erase(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
    ESP_LOGW(TAG, "creds erased");
}

static void sched_save(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_i32(h, "s_mode", s_sched_mode);
    nvs_set_i32(h, "s_bright", s_sched_bright);
    nvs_set_i32(h, "s_hour", s_sched_hour);
    nvs_set_i32(h, "s_min", s_sched_minute);
    nvs_commit(h);
    nvs_close(h);
}

static void sched_load(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
    int32_t v = 0;
    if (nvs_get_i32(h, "s_mode", &v) == ESP_OK) s_sched_mode = v;
    if (nvs_get_i32(h, "s_bright", &v) == ESP_OK) s_sched_bright = v;
    if (nvs_get_i32(h, "s_hour", &v) == ESP_OK) s_sched_hour = v;
    if (nvs_get_i32(h, "s_min", &v) == ESP_OK) s_sched_minute = v;
    nvs_close(h);
}

static void vol_save(int pct)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_i32(h, "vol", pct);
    nvs_commit(h);
    nvs_close(h);
}

static void vol_load(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
    int32_t v = 35;
    if (nvs_get_i32(h, "vol", &v) == ESP_OK && v >= 0 && v <= 100) {
        s_volume = (int)v;
    }
    nvs_close(h);
}

/* ---------------- MQTT ---------------- */

/* ---------------- 设备影子（desired / reported） ----------------
 *
 * desired 是"期望状态"，走 MQTT retain：设备离线时 broker 帮它存着，
 * 设备上线订阅即收到最新一条，自动对齐——这就是"离线命令暂存、上线补发"的最小实现。
 */
static void apply_desired(const char *json_str)
{
    cJSON *root = cJSON_Parse(json_str);
    if (!root) {
        ESP_LOGW(TAG, "desired: bad json: %s", json_str);
        return;
    }
    cJSON *v = cJSON_GetObjectItem(root, "version");
    cJSON *m = cJSON_GetObjectItem(root, "mode");
    cJSON *b = cJSON_GetObjectItem(root, "bright");
    cJSON *r = cJSON_GetObjectItem(root, "rgb");
    cJSON *pw = cJSON_GetObjectItem(root, "power");
    cJSON *pg = cJSON_GetObjectItem(root, "page");
    cJSON *fc = cJSON_GetObjectItem(root, "face");
    cJSON *vl = cJSON_GetObjectItem(root, "vol");

    /* version 校验：忽略旧/乱序/重复的 desired（App 端时间戳单调递增）。
     * 不带 version 的 desired（旧 App / 调试脚本）跳过校验、照常应用。 */
    if (v && cJSON_IsNumber(v)) {
        int64_t version = (int64_t)v->valuedouble;
        if (version <= s_applied_version) {
            ESP_LOGW(TAG, "desired: stale version %lld <= %lld, ignore", version, s_applied_version);
            cJSON_Delete(root);
            return;
        }
        s_applied_version = version;
    }

    if (m && cJSON_IsNumber(m)) {
        int mode = m->valueint;
        if (mode == 4 && r && cJSON_IsString(r)) {
            int rr = 0, gg = 0, bb = 0;
            if (sscanf(r->valuestring, "%2x%2x%2x", &rr, &gg, &bb) == 3) {
                s_custom_r = rr & 0xFF;
                s_custom_g = gg & 0xFF;
                s_custom_b = bb & 0xFF;
                s_mode = 4;
            }
        } else if (mode >= 0 && mode <= 5) {
            s_mode = mode;
        }
        s_mode_start = esp_timer_get_time() / 1000;
    }
    if (b && cJSON_IsNumber(b)) {
        int pct = b->valueint;
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        s_level_pct = pct;
    }
    if (pw && cJSON_IsBool(pw)) {
        s_power = cJSON_IsTrue(pw);
    }
    if (pg && cJSON_IsNumber(pg)) {
        int p = pg->valueint;
        if (p == PET_PAGE_FACE || p == PET_PAGE_CLIMATE) s_page = p;
    }
    if (fc && cJSON_IsNumber(fc)) {
        int f = fc->valueint;
        if (f >= -1 && f < PET_MOOD_COUNT) s_face_cfg = f;
    }
    if (vl && cJSON_IsNumber(vl)) {
        int pct = vl->valueint;
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        bool changed = (pct != s_volume);
        s_volume = pct;
        audio_set_volume(pct);
        if (changed) {
            vol_save(pct);
            if (s_power && pct > 0) audio_play_sfx(AUDIO_SFX_TAP);
        }
    }
    cJSON_Delete(root);
    s_pub_now = true;
    ESP_LOGI(TAG, "desired applied: power=%d mode=%d bright=%d%% vol=%d%% page=%d face=%d version=%lld",
             s_power, s_mode, s_level_pct, s_volume, s_page, s_face_cfg, (long long)s_applied_version);
}

static void mqtt_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_mqtt_event_handle_t e = (esp_mqtt_event_handle_t)data;
    switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED:
        s_mqtt_connected = true;
        tts_audio_subscribe();
        mic_audio_subscribe();
        ESP_LOGI(TAG, "mqtt: connected");
        esp_mqtt_client_subscribe(s_mqtt, s_topic_cmd, 1);
        esp_mqtt_client_subscribe(s_mqtt, s_topic_ota, 1);
        esp_mqtt_client_subscribe(s_mqtt, s_topic_desired, 1);
        break;
    case MQTT_EVENT_SUBSCRIBED:
        ESP_LOGI(TAG, "mqtt: subscribed %s", e->topic ? e->topic : s_topic_cmd);
        break;
    case MQTT_EVENT_DISCONNECTED:
        s_mqtt_connected = false;
        tts_audio_disconnected();
        mic_audio_disconnected();
        ESP_LOGW(TAG, "mqtt: disconnected");
        break;
    case MQTT_EVENT_ERROR:
        ESP_LOGE(TAG, "mqtt: error, type=%d",
                 e->error_handle ? e->error_handle->error_type : -1);
        break;
    case MQTT_EVENT_DATA: {
        if (tts_audio_event(e)) break;
        if (mic_audio_event(e)) break;
        if (e->topic && e->topic_len == strlen(s_topic_ota) && memcmp(e->topic, s_topic_ota, e->topic_len) == 0) {
            char obuf[256] = { 0 };
            int n = e->data_len < (int)sizeof(obuf) - 1 ? e->data_len : (int)sizeof(obuf) - 1;
            memcpy(obuf, e->data, n);
            ESP_LOGI(TAG, "ota cmd: %s", obuf);
            cJSON *oroot = cJSON_Parse(obuf);
            if (oroot) {
                cJSON *u = cJSON_GetObjectItem(oroot, "url");
                cJSON *sg = cJSON_GetObjectItem(oroot, "sig");
                if (u && cJSON_IsString(u)) strncpy(s_ota_url, u->valuestring, sizeof(s_ota_url) - 1);
                if (sg && cJSON_IsString(sg)) strncpy(s_ota_sig, sg->valuestring, sizeof(s_ota_sig) - 1);
                cJSON_Delete(oroot);
                if (s_ota_url[0] && s_ota_sig[0]) {
                    xTaskCreate(ota_task, "ota", 8192, NULL, 5, NULL);
                } else {
                    ESP_LOGE(TAG, "ota cmd missing url or sig");
                }
            } else {
                ESP_LOGE(TAG, "ota cmd bad json (need {url,sig})");
            }
        } else if (e->topic && e->topic_len == strlen(s_topic_desired) && memcmp(e->topic, s_topic_desired, e->topic_len) == 0) {
            char dbuf[256] = { 0 };
            int n = e->data_len < (int)sizeof(dbuf) - 1 ? e->data_len : (int)sizeof(dbuf) - 1;
            memcpy(dbuf, e->data, n);
            ESP_LOGI(TAG, "desired: %s", dbuf);
            apply_desired(dbuf);
        } else {
            char buf[32] = { 0 };
            int n = e->data_len < (int)sizeof(buf) - 1 ? e->data_len : (int)sizeof(buf) - 1;
            memcpy(buf, e->data, n);
            ESP_LOGI(TAG, "mqtt cmd: %s", buf);
            apply_control_cmd(buf, n);
        }
        break;
    }
    default:
        break;
    }
}

static void mqtt_start(void)
{
    if (s_mqtt_started) return;
    s_mqtt_started = true;

    esp_mqtt_client_config_t cfg = { 0 };
    /* B/C 阶段：mqtts + 公共 CA（esp_crt_bundle）+ 用户名密码认证。
     * EMQX Cloud Serverless 只有 8883(mqtts)，TLS 用公共 CA。Host/账号密码待填。 */
    cfg.broker.address.uri = "mqtts://broker.example.com:8883";
    cfg.broker.verification.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.credentials.username = "YOUR_MQTT_USERNAME";
    cfg.credentials.authentication.password = "YOUR_MQTT_PASSWORD";
    cfg.session.keepalive = 30;
    cfg.session.last_will.topic = s_topic_state;
    cfg.session.last_will.msg = "{\"online\":false}";
    cfg.session.last_will.msg_len = 16;
    cfg.session.last_will.qos = 1;
    cfg.session.last_will.retain = 1;
    cfg.network.reconnect_timeout_ms = 5000;
    cfg.buffer.size = 8192; /* One TTS frame per MQTT receive buffer. */

    s_mqtt = esp_mqtt_client_init(&cfg);
    tts_audio_init(s_mqtt, s_dev_id);
    mic_audio_init(s_mqtt, s_dev_id);
    ESP_ERROR_CHECK(esp_mqtt_client_register_event(s_mqtt, ESP_EVENT_ANY_ID,
                                                   mqtt_event_handler, NULL));
    ESP_ERROR_CHECK(esp_mqtt_client_start(s_mqtt));
    ESP_LOGI(TAG, "mqtt: connecting via mqtts");
}

/* ---------------- OTA ---------------- */

/* ECDSA P-256 公钥（64 字节 X||Y），由 tools/sign_ota.py gen-key 生成 */
static const uint8_t s_ota_pubkey[64] = {
    0xB1, 0x26, 0x37, 0x1C, 0x76, 0x1E, 0x70, 0x58,
    0xD2, 0x87, 0xCD, 0x89, 0x09, 0x1C, 0x3A, 0x88,
    0x56, 0xA9, 0x3C, 0x59, 0xD0, 0x81, 0xA7, 0xF2,
    0xD4, 0x56, 0x24, 0x02, 0x81, 0x90, 0xEF, 0xAF,
    0x68, 0x0B, 0x37, 0xC2, 0x72, 0xBD, 0xE7, 0x98,
    0xB3, 0x6A, 0x88, 0xDF, 0xBD, 0x0A, 0xDB, 0x00,
    0x05, 0x29, 0x66, 0xE7, 0x27, 0x34, 0x43, 0x03,
    0x27, 0xCA, 0x14, 0x16, 0x65, 0x3E, 0x44, 0xF3,
};

/* 用硬编码公钥对固件 SHA256 摘要验签（raw r||s，64 字节） */
static bool ota_verify(const uint8_t hash[32], const uint8_t sig[64])
{
    mbedtls_ecp_group grp;
    mbedtls_mpi r, s;
    mbedtls_ecp_point Q;
    mbedtls_ecp_group_init(&grp);
    mbedtls_mpi_init(&r);
    mbedtls_mpi_init(&s);
    mbedtls_ecp_point_init(&Q);

    int ret;
    bool ok = false;
    do {
        ret = mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_SECP256R1);
        ESP_LOGW(TAG, "verify: group_load=%d", ret);
        if (ret != 0) break;
        ret = mbedtls_mpi_read_binary(&r, sig, 32);
        ESP_LOGW(TAG, "verify: read_r=%d", ret);
        if (ret != 0) break;
        ret = mbedtls_mpi_read_binary(&s, sig + 32, 32);
        ESP_LOGW(TAG, "verify: read_s=%d", ret);
        if (ret != 0) break;
        unsigned char pubkey[65];
        pubkey[0] = 0x04;
        memcpy(pubkey + 1, s_ota_pubkey, 64);
        ret = mbedtls_ecp_point_read_binary(&grp, &Q, pubkey, 65);
        ESP_LOGW(TAG, "verify: point_read=%d", ret);
        if (ret != 0) break;
        ret = mbedtls_ecdsa_verify(&grp, hash, 32, &Q, &r, &s);
        ESP_LOGW(TAG, "verify: ecdsa_verify=%d", ret);
        ok = (ret == 0);
    } while (0);

    ESP_LOGW(TAG, "verify: hash=%02x%02x%02x%02x%02x%02x%02x%02x sig=%02x%02x%02x%02x",
             hash[0], hash[1], hash[2], hash[3], hash[4], hash[5], hash[6], hash[7],
             sig[0], sig[1], sig[2], sig[3]);

    mbedtls_ecp_group_free(&grp);
    mbedtls_mpi_free(&r);
    mbedtls_mpi_free(&s);
    mbedtls_ecp_point_free(&Q);
    return ok;
}

/**
 * 从 HTTP 地址下载新固件，写到"未激活"的 app 分区，切换启动分区后重启。
 * 流程：取下一个可写分区 → esp_ota_begin → 循环 http read + esp_ota_write → esp_ota_end
 *        → esp_ota_set_boot_partition → esp_restart
 * 任何一步失败都直接放弃：旧分区纹丝不动，下次还是从旧版启动。
 */
static void ota_do_update(const char *url, const char *sig_url)
{
    const esp_partition_t *update = esp_ota_get_next_update_partition(NULL);
    if (!update) {
        ESP_LOGE(TAG, "OTA: no update partition");
        return;
    }
    ESP_LOGI(TAG, "OTA: target partition '%s'", update->label);

    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 15000,
        .buffer_size = 4096,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        ESP_LOGE(TAG, "OTA: http init failed");
        return;
    }
    if (esp_http_client_open(client, 0) != ESP_OK) {
        ESP_LOGE(TAG, "OTA: http open failed");
        esp_http_client_cleanup(client);
        return;
    }
    int content_len = esp_http_client_fetch_headers(client);
    if (content_len <= 0) {
        ESP_LOGE(TAG, "OTA: fetch headers failed (%d)", content_len);
        esp_http_client_cleanup(client);
        return;
    }
    ESP_LOGI(TAG, "OTA: content length = %d bytes", content_len);

    esp_ota_handle_t handle = 0;
    if (esp_ota_begin(update, OTA_SIZE_UNKNOWN, &handle) != ESP_OK) {
        ESP_LOGE(TAG, "OTA: begin failed");
        esp_http_client_cleanup(client);
        return;
    }

    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);

    char buf[4096];
    int read = 0;
    int written = 0;
    s_ota_progress = 0;
    while ((read = esp_http_client_read(client, buf, sizeof(buf))) > 0) {
        mbedtls_sha256_update(&sha, (const unsigned char *)buf, read);
        if (esp_ota_write(handle, buf, read) != ESP_OK) {
            ESP_LOGE(TAG, "OTA: write failed at %d bytes", written);
            mbedtls_sha256_free(&sha);
            esp_ota_abort(handle);
            esp_http_client_cleanup(client);
            s_ota_progress = -1;
            return;
        }
        written += read;
        s_ota_progress = (int)((int64_t)written * 100 / content_len);
        ESP_LOGI(TAG, "OTA: progress %d/%d", written, content_len);
    }
    esp_http_client_cleanup(client);

    unsigned char hash[32];
    mbedtls_sha256_finish(&sha, hash);
    mbedtls_sha256_free(&sha);

    if (esp_ota_end(handle) != ESP_OK) {
        ESP_LOGE(TAG, "OTA: end failed");
        s_ota_progress = -1;
        return;
    }

    /* 下载签名并验签：失败则放弃（不切换启动分区，旧固件继续跑） */
    esp_http_client_config_t sig_cfg = {
        .url = sig_url,
        .timeout_ms = 15000,
        .buffer_size = 512,
    };
    esp_http_client_handle_t sclient = esp_http_client_init(&sig_cfg);
    if (!sclient) {
        ESP_LOGE(TAG, "OTA: sig http init failed");
        s_ota_progress = -1;
        return;
    }
    unsigned char sig[64];
    int sig_len = 0;
    if (esp_http_client_open(sclient, 0) == ESP_OK) {
        esp_http_client_fetch_headers(sclient);
        while (sig_len < (int)sizeof(sig)) {
            int r = esp_http_client_read(sclient, (char *)sig + sig_len, sizeof(sig) - sig_len);
            if (r <= 0) break;
            sig_len += r;
        }
    }
    esp_http_client_cleanup(sclient);

    if (sig_len != 64) {
        ESP_LOGE(TAG, "OTA: bad signature length %d", sig_len);
        s_ota_progress = -1;
        return;
    }
    if (!ota_verify(hash, sig)) {
        ESP_LOGE(TAG, "OTA: signature verification FAILED, reject");
        s_ota_progress = -1;
        return;
    }
    ESP_LOGI(TAG, "OTA: signature verified");

    if (esp_ota_set_boot_partition(update) != ESP_OK) {
        ESP_LOGE(TAG, "OTA: set boot partition failed");
        s_ota_progress = -1;
        return;
    }
    s_ota_progress = 100;
    ESP_LOGI(TAG, "OTA: success (%d bytes), rebooting now", written);
    esp_restart();
}

static void ota_task(void *arg)
{
    ota_do_update(s_ota_url, s_ota_sig);
    vTaskDelete(NULL);
}

/* ---------------- Wi-Fi ---------------- */

static void wifi_reconnect_cb(void *arg)
{
    ESP_LOGI(TAG, "wifi: retry now");
    esp_wifi_connect();
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *d = (wifi_event_sta_disconnected_t *)data;
        s_wifi_connected = false;
        snprintf(s_prov_stage, sizeof(s_prov_stage), "WIFI RETRY (%d)", d->reason);
        ESP_LOGW(TAG, "wifi: disconnected reason=%d, retry in 3s", d->reason);
        /* 连续失败 3 次就把原因推给 App，别让用户干等 30 秒超时 */
        if (++s_fail_count == 3) {
            char err[32];
            snprintf(err, sizeof(err), "ERR:wifi:%d", d->reason);
            prov_notify(err);
        }
        if (s_reconnect_timer) esp_timer_start_once(s_reconnect_timer, 3 * 1000 * 1000);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = (ip_event_got_ip_t *)data;
        s_fail_count = 0;
        s_wifi_connected = true;
        snprintf(s_prov_stage, sizeof(s_prov_stage), "ONLINE");
        ESP_LOGI(TAG, "wifi: connected, ip=" IPSTR, IP2STR(&e->ip_info.ip));
        char msg[64];
        snprintf(msg, sizeof(msg), "CONNECTED " IPSTR, IP2STR(&e->ip_info.ip));
        extern void prov_notify(const char *msg);
        prov_notify(msg);
        /* 配网成功后告诉 App 自己的 id，App 才知道要订阅 iotlab/<id>/state */
        snprintf(msg, sizeof(msg), "ID %s", s_dev_id);
        prov_notify(msg);
        /* SNTP 时间同步：定时任务 + TLS 证书有效期校验依赖设备时间正确 */
        static bool sntp_started = false;
        if (!sntp_started) {
            sntp_started = true;
            esp_sntp_config_t sntp_cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
            esp_netif_sntp_init(&sntp_cfg);
        }
        mqtt_start();
    }
}

static void wifi_begin(const char *ssid, const char *pass)
{
    static bool inited = false;
    if (!inited) {
        inited = true;
        ESP_ERROR_CHECK(esp_netif_init());
        ESP_ERROR_CHECK(esp_event_loop_create_default());
        esp_netif_create_default_wifi_sta();

        wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
        ESP_ERROR_CHECK(esp_wifi_init(&cfg));
        ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                            wifi_event_handler, NULL, NULL));
        ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                            wifi_event_handler, NULL, NULL));

        const esp_timer_create_args_t args = {
            .callback = wifi_reconnect_cb,
            .name = "wifi_reconnect",
        };
        ESP_ERROR_CHECK(esp_timer_create(&args, &s_reconnect_timer));
    }

    wifi_config_t wc = { 0 };
    strncpy((char *)wc.sta.ssid, ssid, sizeof(wc.sta.ssid) - 1);
    strncpy((char *)wc.sta.password, pass, sizeof(wc.sta.password) - 1);
    wc.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_LOGI(TAG, "wifi: connecting to '%s'", ssid);
}

/* ---------------- BLE ---------------- */

enum {
    IDX_SVC,
    IDX_WR_DECL, IDX_WR_VAL,
    IDX_NTF_DECL, IDX_NTF_VAL, IDX_NTF_CFG,
    IDX_NUM
};

static uint16_t pri_svc_uuid      = ESP_GATT_UUID_PRI_SERVICE; /* 0x2800 */
static uint16_t prim_service_uuid = 0xFFF0;
static uint16_t char_decl_uuid    = 0x2803;
static uint16_t wr_uuid           = 0xFFF1;
static uint16_t ntf_uuid          = 0xFFF2;
static uint16_t ccc_uuid          = 0x2902;
static uint8_t  ccc_value[2]      = { 0x00, 0x00 };

static uint8_t wr_decl[3]  = { ESP_GATT_CHAR_PROP_BIT_WRITE | ESP_GATT_CHAR_PROP_BIT_WRITE_NR, 0x00, 0x00 };
static uint8_t ntf_decl[3] = { ESP_GATT_CHAR_PROP_BIT_NOTIFY, 0x00, 0x00 };

static const esp_gatts_attr_db_t gatt_db[IDX_NUM] = {
    [IDX_SVC] = {
        { ESP_GATT_AUTO_RSP },
        { ESP_UUID_LEN_16, (uint8_t *)&pri_svc_uuid, ESP_GATT_PERM_READ,
          sizeof(uint16_t), sizeof(uint16_t), (uint8_t *)&prim_service_uuid }
    },
    [IDX_WR_DECL] = {
        { ESP_GATT_AUTO_RSP },
        { ESP_UUID_LEN_16, (uint8_t *)&char_decl_uuid, ESP_GATT_PERM_READ,
          sizeof(wr_decl), sizeof(wr_decl), wr_decl }
    },
    [IDX_WR_VAL] = {
        { ESP_GATT_AUTO_RSP },
        { ESP_UUID_LEN_16, (uint8_t *)&wr_uuid, ESP_GATT_PERM_WRITE_ENCRYPTED,
          512, 0, NULL }
    },
    [IDX_NTF_DECL] = {
        { ESP_GATT_AUTO_RSP },
        { ESP_UUID_LEN_16, (uint8_t *)&char_decl_uuid, ESP_GATT_PERM_READ,
          sizeof(ntf_decl), sizeof(ntf_decl), ntf_decl }
    },
    [IDX_NTF_VAL] = {
        { ESP_GATT_AUTO_RSP },
        { ESP_UUID_LEN_16, (uint8_t *)&ntf_uuid, ESP_GATT_PERM_READ,
          512, 0, NULL }
    },
    [IDX_NTF_CFG] = {
        { ESP_GATT_AUTO_RSP },
        { ESP_UUID_LEN_16, (uint8_t *)&ccc_uuid, ESP_GATT_PERM_READ | ESP_GATT_PERM_WRITE,
          sizeof(ccc_value), sizeof(ccc_value), ccc_value }
    },
};

static uint8_t adv_raw[] = {
    0x02, 0x01, 0x06,             /* flags */
    0x03, 0x03, 0xF0, 0xFF,       /* 16-bit service 0xFFF0 */
};
static uint8_t scan_rsp[] = {
    0x0B, 0x09, 'E', 'S', 'P', '3', '2', '-', 'P', 'R', 'O', 'V',
};

static esp_ble_adv_params_t adv_params = {
    .adv_int_min       = 0x20,
    .adv_int_max       = 0x40,
    .adv_type          = ADV_TYPE_IND,
    .own_addr_type     = BLE_ADDR_TYPE_PUBLIC,
    .channel_map       = ADV_CHNL_ALL,
    .adv_filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY,
};

void prov_notify(const char *msg)
{
    if (s_gatts_if == 0 || !s_connected) {
        ESP_LOGW(TAG, "notify skipped: not connected");
        return;
    }
    uint16_t len = strlen(msg);
    if (len > 200) len = 200;
    esp_err_t err = esp_ble_gatts_send_indicate(s_gatts_if, s_conn_id, s_handles[IDX_NTF_VAL],
                                                len, (uint8_t *)msg, false);
    ESP_LOGI(TAG, "notify: %s (ret=%d)", msg, err);
}

static void start_adv(void)
{
    esp_ble_gap_config_adv_data_raw(adv_raw, sizeof(adv_raw));
    esp_ble_gap_config_scan_rsp_data_raw(scan_rsp, sizeof(scan_rsp));
}

static void process_cmd(const uint8_t *data, uint16_t len)
{
    char buf[300];
    if (len >= sizeof(buf)) len = sizeof(buf) - 1;
    memcpy(buf, data, len);
    buf[len] = 0;
    ESP_LOGI(TAG, "cmd(len=%d): %s", len, buf);

    if (buf[0] == 'S' && buf[1] == ':') {
        strncpy(s_pending_ssid, buf + 2, sizeof(s_pending_ssid) - 1);
        prov_notify("OK");
    } else if (buf[0] == 'P' && buf[1] == ':') {
        strncpy(s_pending_pass, buf + 2, sizeof(s_pending_pass) - 1);
        prov_notify("OK");
    } else if (buf[0] == 'C') {
        if (s_pending_ssid[0] == 0) {
            prov_notify("ERR:no-ssid");
            return;
        }
        creds_save(s_pending_ssid, s_pending_pass);
        s_provisioned = true;
        snprintf(s_prov_stage, sizeof(s_prov_stage), "CONNECTING WIFI...");
        prov_notify("CONNECTING");
        esp_ble_gap_stop_advertising();
        wifi_begin(s_pending_ssid, s_pending_pass);
    } else if (apply_control_cmd(buf, len)) {
        prov_notify("OK");
    } else if (buf[0] == 'R') {
        creds_erase();
        prov_notify("RESET");
        vTaskDelay(pdMS_TO_TICKS(300));
        esp_restart();
    } else {
        prov_notify("ERR:unknown");
    }
}

static void gatts_event_handler(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if,
                                esp_ble_gatts_cb_param_t *param)
{
    switch (event) {
    case ESP_GATTS_REG_EVT:
        s_gatts_if = gatts_if;
        ESP_LOGI(TAG, "create_attr_tab ret=%d",
                 esp_ble_gatts_create_attr_tab(gatt_db, gatts_if, IDX_NUM, 0));
        break;
    case ESP_GATTS_CREAT_ATTR_TAB_EVT:
        ESP_LOGI(TAG, "attr tab evt: status=%d num_handle=%d",
                 param->add_attr_tab.status, param->add_attr_tab.num_handle);
        if (param->add_attr_tab.status == ESP_GATT_OK) {
            memcpy(s_handles, param->add_attr_tab.handles, IDX_NUM * sizeof(uint16_t));
            ESP_LOGI(TAG, "handles: svc=%d wr=%d ntf=%d cfg=%d",
                     s_handles[IDX_SVC], s_handles[IDX_WR_VAL],
                     s_handles[IDX_NTF_VAL], s_handles[IDX_NTF_CFG]);
            esp_ble_gatts_start_service(s_handles[IDX_SVC]);
            start_adv();
        } else {
            ESP_LOGE(TAG, "attr tab failed: %d", param->add_attr_tab.status);
        }
        break;
    case ESP_GATTS_CONNECT_EVT:
        s_conn_id = param->connect.conn_id;
        s_connected = true;
        ESP_LOGI(TAG, "ble: connected, conn_id=%d", s_conn_id);
        esp_ble_gatt_set_local_mtu(517);
        break;
    case ESP_GATTS_MTU_EVT:
        ESP_LOGI(TAG, "ble: mtu=%d", param->mtu.mtu);
        break;
    case ESP_GATTS_DISCONNECT_EVT:
        ESP_LOGW(TAG, "ble: disconnected");
        s_connected = false;
        s_conn_id = 0;
        if (!s_provisioned) start_adv();
        break;
    case ESP_GATTS_WRITE_EVT:
        if (param->write.handle == s_handles[IDX_NTF_CFG]) {
            ESP_LOGI(TAG, "cccd write: len=%d value=%d", param->write.len,
                     param->write.len > 0 ? param->write.value[0] : -1);
        } else if (param->write.handle == s_handles[IDX_WR_VAL] && param->write.len > 0) {
            process_cmd(param->write.value, param->write.len);
        }
        break;
    default:
        break;
    }
}

static void gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param)
{
    switch (event) {
    case ESP_GAP_BLE_ADV_DATA_RAW_SET_COMPLETE_EVT:
        esp_ble_gap_start_advertising(&adv_params);
        break;
    case ESP_GAP_BLE_ADV_START_COMPLETE_EVT:
        if (param->adv_start_cmpl.status == ESP_BT_STATUS_SUCCESS) {
            ESP_LOGI(TAG, "ble: advertising as ESP32-PROV");
        } else {
            ESP_LOGE(TAG, "adv start failed: %d", param->adv_start_cmpl.status);
        }
        break;
    case ESP_GAP_BLE_SEC_REQ_EVT:
        /* 手机请求配对：接受（just works），否则配对会卡住 */
        ESP_LOGI(TAG, "ble: pairing request, accepting");
        esp_ble_gap_security_rsp(param->ble_security.ble_req.bd_addr, true);
        break;
    case ESP_GAP_BLE_AUTH_CMPL_EVT:
        if (param->ble_security.auth_cmpl.success) {
            ESP_LOGI(TAG, "ble: paired successfully");
        } else {
            ESP_LOGW(TAG, "ble: pairing failed, reason=%d", param->ble_security.auth_cmpl.fail_reason);
        }
        break;
    default:
        break;
    }
}

static void bt_start(void)
{
    if (s_ble_started) return;
    s_ble_started = true;

    ESP_ERROR_CHECK(esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT));
    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_bt_controller_init(&bt_cfg));
    ESP_ERROR_CHECK(esp_bt_controller_enable(ESP_BT_MODE_BLE));
    ESP_ERROR_CHECK(esp_bluedroid_init());
    ESP_ERROR_CHECK(esp_bluedroid_enable());

    ESP_ERROR_CHECK(esp_ble_gatts_register_callback(gatts_event_handler));
    ESP_ERROR_CHECK(esp_ble_gap_register_callback(gap_event_handler));

    /* D1 阶段：BLE 配网加配对鉴权。just works（Legacy Bond + 无 IO），
     * 写特征已要求加密，App 必须先配对才能写 Wi-Fi 凭据。
     * 注：不用 SC（Secure Connections），MIUI 与 SC 配对有兼容性问题（LTK 派生 link_key 失败）。 */
    uint8_t auth_req = ESP_LE_AUTH_BOND;
    esp_ble_gap_set_security_param(ESP_BLE_SM_AUTHEN_REQ_MODE, &auth_req, sizeof(auth_req));
    uint8_t iocap = ESP_IO_CAP_NONE;
    esp_ble_gap_set_security_param(ESP_BLE_SM_IOCAP_MODE, &iocap, sizeof(iocap));
    uint8_t key_size = 16;
    esp_ble_gap_set_security_param(ESP_BLE_SM_MAX_KEY_SIZE, &key_size, sizeof(key_size));

    ESP_ERROR_CHECK(esp_ble_gatts_app_register(0));
    ESP_ERROR_CHECK(esp_ble_gatt_set_local_mtu(517));
}

/* 本地触摸改动 power/page/face 时回调：更新影子状态并立刻回报 App */
static void on_pet_ui_change(bool power, int page, int face)
{
    s_power = power;
    s_page = page;
    s_face_cfg = face;
    s_pub_now = true;
    ESP_LOGI(TAG, "ui local change: power=%d page=%d face=%d", power, page, face);
}

static void on_pet_voice_talk(pet_voice_event_t event)
{
    if (event == VOICE_TOUCH_DOWN) {
        mic_audio_prepare();
    } else if (event == VOICE_TOUCH_CANCEL) {
        mic_audio_discard();
    } else if (event == VOICE_TOUCH_HOLD) {
        if (!s_power) {
            s_power = true;
            audio_set_muted(false);
            s_pub_now = true;
        }
        mic_audio_talk_start();
    } else {
        mic_audio_talk_stop();
    }
}

/* ---------------- main ---------------- */

void app_main(void)
{
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    ESP_LOGI(TAG, "target=%s cores=%d rev=%d idf=%s", CONFIG_IDF_TARGET, chip.cores,
             chip.revision, esp_get_idf_version());
    ESP_LOGI(TAG, "fw version: %s", esp_app_get_description()->version);

    ESP_ERROR_CHECK(nvs_flash_init());

    /* OTA 回滚：新固件能跑到这里说明基本正常，标记有效、取消"待验证"状态。
     * 只有从 ota_0/ota_1 启动时才需要这一步；factory 槽不参与回滚。 */
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (running && running->subtype != ESP_PARTITION_SUBTYPE_APP_FACTORY) {
        esp_ota_mark_app_valid_cancel_rollback();
    }

    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(s_dev_id, sizeof(s_dev_id), "%02x%02x%02x", mac[3], mac[4], mac[5]);
    snprintf(s_topic_state, sizeof(s_topic_state), "iotlab/%s/state", s_dev_id);
    snprintf(s_topic_cmd, sizeof(s_topic_cmd), "iotlab/%s/cmd", s_dev_id);
    snprintf(s_topic_ota, sizeof(s_topic_ota), "iotlab/%s/ota", s_dev_id);
    snprintf(s_topic_desired, sizeof(s_topic_desired), "iotlab/%s/desired", s_dev_id);
    ESP_LOGI(TAG, "device id=%s", s_dev_id);

    led_init();
    all_off();

    /* 后台异步传感器采集（SCL=GPIO5, SDA=GPIO8）+ CPU1 LVGL 屏幕与触摸 + 双 I2S 音频引擎 */
    vol_load();
    sensor_env_start();
    pet_ui_init(on_pet_ui_change);
    pet_ui_set_voice_cb(on_pet_voice_talk);
    audio_io_start();
    audio_set_volume(s_volume);
    audio_play_sfx(AUDIO_SFX_BOOT);
    ESP_LOGI(TAG, "heap: internal=%uKB psram=%uKB",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));

    gpio_config_t io = {
        .pin_bit_mask = 1ULL << BTN,
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io));

    /* 设置时区为 UTC+8（北京时间），localtime_r / 定时任务按本地时间判时 */
    setenv("TZ", "CST-8", 1);
    tzset();

    sched_load();

    if (creds_load(s_ssid, sizeof(s_ssid), s_pass, sizeof(s_pass))) {
        s_provisioned = true;
        ESP_LOGI(TAG, "found creds for '%s', connecting", s_ssid);
        wifi_begin(s_ssid, s_pass);
    } else {
        ESP_LOGW(TAG, "no creds, entering BLE provisioning");
        snprintf(s_prov_stage, sizeof(s_prov_stage), "WAITING APP...");
        bt_start();
    }

    int64_t last_pub = 0;
    int64_t last_render = 0;
    int64_t last_ui_sync = 0;
    int64_t last_mic_log = 0;
    int64_t pressed_at = 0;
    bool long_fired = false;

    while (true) {
        int64_t now = esp_timer_get_time() / 1000;

        /* 1. TTP223 触摸手势轮询（单击切表情/唤醒，双击切气候时钟页，三击戳晕，长按摸头） */
        pet_ui_poll_touch(now);

        /* 2. BOOT 按键：短按切换电源软开关（息屏+灭灯），长按 5 秒清凭据重启 */
        bool down = (gpio_get_level(BTN) == 0);
        if (down && pressed_at == 0) {
            pressed_at = now;
            long_fired = false;
        } else if (!down && pressed_at != 0) {
            int64_t held = now - pressed_at;
            pressed_at = 0;
            if (!long_fired && held < SHORT_PRESS_MS) {
                s_power = !s_power;
                s_pub_now = true;
                ESP_LOGI(TAG, "BOOT short press -> power=%d", s_power);
            }
        } else if (down && !long_fired && (now - pressed_at) >= LONG_PRESS_MS) {
            long_fired = true;
            ESP_LOGW(TAG, "long press: clear creds and restart");
            creds_erase();
            vTaskDelay(pdMS_TO_TICKS(200));
            esp_restart();
        }

        /* 3. 每 100ms 同步传感器快照与系统状态给屏幕 UI */
        if (now - last_ui_sync >= 100) {
            last_ui_sync = now;
            sensor_env_t env = { 0 };
            sensor_env_get(&env);
            if (env.aht_ok) { s_temp = env.temp; s_humidity = env.humidity; }
            if (env.ens_ok) { s_tvoc = env.tvoc; s_eco2 = env.eco2; s_aqi = env.aqi; }

            pet_ui_status_t st = { 0 };
            st.power = s_power;
            st.brightness = s_level_pct;
            st.page = s_page;
            st.face = s_face_cfg;
            st.ota_progress = s_ota_progress;
            st.ble_prov_active = !s_provisioned && s_ble_started;
            st.mqtt_online = s_mqtt_connected;
            st.wifi_connected = s_wifi_connected;
            strncpy(st.dev_id, s_dev_id, sizeof(st.dev_id) - 1);
            strncpy(st.prov_stage, s_prov_stage, sizeof(st.prov_stage) - 1);
            st.env = env;
            pet_ui_sync_status(&st);
            audio_set_muted(!s_power);
        }

        /* 每 2 秒打印一次 INMP441 麦克风实时音量（便于串口验收说话/拍手反应） */
        if (now - last_mic_log >= 2000) {
            last_mic_log = now;
            audio_mic_t mic = { 0 };
            audio_mic_get(&mic);
            ESP_LOGI(TAG, "mic: ok=%d frames=%lu rms=%d peak=%d db=%.1f lvl=%u%% bands=[%u,%u,%u,%u,%u,%u,%u]",
                     mic.mic_ok, (unsigned long)mic.frames, mic.rms, mic.peak_rms, mic.db, mic.level,
                     mic.bands[0], mic.bands[1], mic.bands[2], mic.bands[3],
                     mic.bands[4], mic.bands[5], mic.bands[6]);
            audio_mic_reset_peak();
        }

        /* 4. 定时任务：到点执行（每天一次，SNTP 时间） */
        if (s_sched_hour >= 0) {
            time_t tnow = time(NULL);
            struct tm tmv;
            localtime_r(&tnow, &tmv);
            if (tmv.tm_hour == s_sched_hour && tmv.tm_min == s_sched_minute && tmv.tm_yday != s_sched_last_yday) {
                s_sched_last_yday = tmv.tm_yday;
                s_mode = s_sched_mode % 6;
                s_mode_start = now;
                s_level_pct = s_sched_bright;
                s_power = (s_sched_bright > 0);
                s_pub_now = true;
                ESP_LOGI(TAG, "schedule triggered: mode=%d bright=%d%%", s_sched_mode, s_sched_bright);
            }
        }

        if (now - last_render >= RENDER_MS) {
            last_render = now;
            led_render(now);
        }

        if (s_mqtt_connected && (s_pub_now || (now - last_pub) >= (s_ota_progress >= 0 ? 500 : 2000))) {
            s_pub_now = false;
            last_pub = now;
            wifi_ap_record_t ap = { 0 };
            int rssi = 0;
            if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) rssi = ap.rssi;
            char payload[448];
            int rr = 0, gg = 0, bb = 255;
            switch (s_mode) {
            case 0: rr = 255; gg = 0; bb = 0; break;
            case 1: rr = 0; gg = 255; bb = 0; break;
            case 2: rr = 255; gg = 255; bb = 0; break;
            case 4: rr = s_custom_r; gg = s_custom_g; bb = s_custom_b; break;
            case 5: rr = s_env_r; gg = s_env_g; bb = s_env_b; break;
            default: break;
            }
            const char *ver = esp_app_get_description()->version;
            time_t now_time = time(NULL);
            int active_face = pet_ui_get_active_face();
            if (s_ota_progress >= 0) {
                snprintf(payload, sizeof(payload),
                         "{\"online\":true,\"tts\":true,\"tts_stream\":true,\"mic\":true,\"power\":%s,\"mode\":%d,\"bright\":%d,\"vol\":%d,\"rgb\":\"%02X%02X%02X\",\"page\":%d,\"face\":%d,\"active_face\":%d,\"rssi\":%d,\"uptime\":%lld,\"firmware\":\"%s\",\"ota\":%d,\"version\":%lld,\"time\":%lld,\"temp\":%.1f,\"humidity\":%.1f,\"tvoc\":%d,\"eco2\":%d,\"aqi\":%d}",
                         s_power ? "true" : "false", s_mode, s_level_pct, s_volume, rr, gg, bb, s_page, s_face_cfg, active_face,
                         rssi, (long long)(now / 1000), ver, s_ota_progress, (long long)s_applied_version, (long long)now_time,
                         s_temp, s_humidity, s_tvoc, s_eco2, s_aqi);
            } else {
                snprintf(payload, sizeof(payload),
                         "{\"online\":true,\"tts\":true,\"tts_stream\":true,\"mic\":true,\"power\":%s,\"mode\":%d,\"bright\":%d,\"vol\":%d,\"rgb\":\"%02X%02X%02X\",\"page\":%d,\"face\":%d,\"active_face\":%d,\"rssi\":%d,\"uptime\":%lld,\"firmware\":\"%s\",\"version\":%lld,\"time\":%lld,\"temp\":%.1f,\"humidity\":%.1f,\"tvoc\":%d,\"eco2\":%d,\"aqi\":%d}",
                         s_power ? "true" : "false", s_mode, s_level_pct, s_volume, rr, gg, bb, s_page, s_face_cfg, active_face,
                         rssi, (long long)(now / 1000), ver, (long long)s_applied_version, (long long)now_time,
                         s_temp, s_humidity, s_tvoc, s_eco2, s_aqi);
            }
            esp_mqtt_client_publish(s_mqtt, s_topic_state, payload, 0, 0, 1);
            ESP_LOGI(TAG, "pub: %s", payload);
        }

        vTaskDelay(pdMS_TO_TICKS(TICK_MS));
    }
}
