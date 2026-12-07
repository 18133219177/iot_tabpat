/*
 * pet_ui.c — 1.54" IPS ST7789 (240x240) + LVGL 8.4 (CPU1)
 *
 * 完整功能：
 *   - Page 0: 21 种弹簧物理表情 + 赛博朋克主题包（支持 face=-1 按真实环境自动联动）
 *   - Page 1: 赛博气候时钟 HUD（SNTP 北京时间 + 实时温度/湿度/AQI 环形表/eCO2/TVOC）
 *   - 系统覆盖页: BLE 配网引导页 & ECDSA 签名 OTA 进度环
 *   - LEDC PWM 背光调光（联动 App 亮度滑块与 power 软开关）
 *   - TTP223 多手势: 单击切表情/唤醒 | 双击切气候时钟页 | 三击戳晕 | 长按摸头
 */

#include "pet_ui.h"
#include "audio_io.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lvgl_port.h"
#include "lvgl.h"

#define TAG "PET_UI"

/* ---------------- 引脚定义（与硬件接线 100% 一致） ---------------- */
#define LCD_HOST        SPI2_HOST
#define LCD_H_RES       240
#define LCD_V_RES       240
#define LCD_PIXEL_CLK   (40 * 1000 * 1000)

#define PIN_LCD_SCLK    GPIO_NUM_12
#define PIN_LCD_MOSI    GPIO_NUM_11
#define PIN_LCD_CS      GPIO_NUM_10
#define PIN_LCD_DC      GPIO_NUM_13
#define PIN_LCD_RST     GPIO_NUM_14
#define PIN_LCD_BLK     GPIO_NUM_9

#define PIN_TOUCH_SIG   GPIO_NUM_6
#define PIN_TOUCH_VCC   GPIO_NUM_7

/* ---------------- 弹簧物理标量 ---------------- */
typedef struct {
    float val;
    float vel;
    float target;
} spring_t;

static void spring_init(spring_t *s, float v) { s->val = v; s->vel = 0.0f; s->target = v; }
static void spring_step(spring_t *s, float k, float d)
{
    s->vel = (s->vel + (s->target - s->val) * k) * d;
    s->val += s->vel;
}
static float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

/* ---------------- 21 种表情枚举 ---------------- */
typedef enum {
    MOOD_NORMAL = 0,
    MOOD_HAPPY,
    MOOD_CURIOUS,
    MOOD_UWU,
    MOOD_STARRY,
    MOOD_COOL,
    MOOD_SLEEPY,
    MOOD_SAD,
    MOOD_ANGRY,
    MOOD_DIZZY,
    MOOD_HEART,
    MOOD_MUSIC,
    MOOD_CODING,
    MOOD_GHOST,
    MOOD_FREEZING,
    MOOD_SCANNER,
    MOOD_CYBER_GLITCH,
    MOOD_NETRUNNER,
    MOOD_SYNTHWAVE,
    MOOD_OVERDRIVE,
    MOOD_MATRIX,
    MOOD_COUNT,
    /* 互动彩蛋临时态 */
    MOOD_PETTING,
    MOOD_SURPRISED,
    MOOD_DIZZY_TEMP
} pet_mood_t;

static const char *mood_name(pet_mood_t m)
{
    switch (m) {
    case MOOD_NORMAL:       return "NORMAL";
    case MOOD_HAPPY:        return "HAPPY ^_^";
    case MOOD_CURIOUS:      return "CURIOUS o_o";
    case MOOD_UWU:          return "UWU >w<";
    case MOOD_STARRY:       return "STARRY *_*";
    case MOOD_COOL:         return "COOL B-)";
    case MOOD_SLEEPY:       return "SLEEPY zzz";
    case MOOD_SAD:          return "SAD T_T";
    case MOOD_ANGRY:        return "ANGRY >_<";
    case MOOD_DIZZY:        return "DIZZY @_@";
    case MOOD_HEART:        return "HEART <3";
    case MOOD_MUSIC:        return "MUSIC MODE";
    case MOOD_CODING:       return "CODING </>";
    case MOOD_GHOST:        return "BOO! GHOST";
    case MOOD_FREEZING:     return "BRRR! COLD";
    case MOOD_SCANNER:      return "CYBER SCAN";
    case MOOD_CYBER_GLITCH: return "GLITCH // ERR";
    case MOOD_NETRUNNER:    return "NETRUNNER HUD";
    case MOOD_SYNTHWAVE:    return "NIGHT CITY 2077";
    case MOOD_OVERDRIVE:    return "SANDEVISTAN !!";
    case MOOD_MATRIX:       return "MATRIX RAIN";
    case MOOD_PETTING:      return "LOVE IT <3";
    case MOOD_SURPRISED:    return "WHOA!!";
    case MOOD_DIZZY_TEMP:   return "SO DIZZY @_@";
    default:                return "";
    }
}

typedef struct {
    spring_t cx, cy, w, h, r, top_lid, bot_smile;
} eye_phys_t;

typedef struct {
    eye_phys_t L, R;
    spring_t mouth_w, mouth_h, mouth_y, blush_opa;
    spring_t col_r, col_g, col_b;
    float stiffness, damping;
} face_phys_t;

/* ---------------- 屏幕顶层页面容器 ---------------- */
static lv_obj_t *s_layer_face = NULL;
static lv_obj_t *s_layer_climate = NULL;
static lv_obj_t *s_layer_sys = NULL;
static lv_obj_t *s_status_dot = NULL;

/* 系统覆盖页控件（BLE 配网 / OTA 进度） */
static lv_obj_t *s_sys_arc = NULL;
static lv_obj_t *s_sys_title = NULL;
static lv_obj_t *s_sys_big = NULL;
static lv_obj_t *s_sys_sub = NULL;

/* 赛博气候时钟页控件 */
static lv_obj_t *s_cli_time = NULL;
static lv_obj_t *s_cli_temp = NULL;
static lv_obj_t *s_cli_status = NULL;
static lv_obj_t *s_cli_humi = NULL;
static lv_obj_t *s_cli_aqi_arc = NULL;
static lv_obj_t *s_cli_aqi_val = NULL;
static lv_obj_t *s_cli_gas = NULL;
static lv_obj_t *s_cli_corners[4];
static lv_point_t s_cli_c_pts[4][3];

/* 表情页全部矢量控件 */
#define SYNTH_RAD_CNT 7
#define SYNTH_H_CNT   5
#define MATRIX_COLS   8
#define EQ_BAR_COUNT  7

static lv_obj_t *s_synth_sun = NULL, *s_synth_cuts[4], *s_synth_horizon = NULL;
static lv_obj_t *s_synth_rad[SYNTH_RAD_CNT], *s_synth_hlines[SYNTH_H_CNT], *s_synth_tag = NULL;
static lv_point_t s_synth_rad_pts[SYNTH_RAD_CNT][2];

static lv_obj_t *s_mat_tail[MATRIX_COLS], *s_mat_head[MATRIX_COLS];
static lv_obj_t *s_ghost_mag_l = NULL, *s_ghost_mag_r = NULL, *s_ghost_yel_l = NULL, *s_ghost_yel_r = NULL;
static lv_obj_t *s_blush_l = NULL, *s_blush_r = NULL;
static lv_obj_t *s_eye_l = NULL, *s_eye_r = NULL;
static lv_obj_t *s_mask_bot_l = NULL, *s_mask_bot_r = NULL, *s_mask_top_l = NULL, *s_mask_top_r = NULL;
static lv_obj_t *s_mouth = NULL, *s_mouth_cut = NULL;
static lv_obj_t *s_brow_l = NULL, *s_brow_r = NULL;
static lv_point_t s_brow_pts_l[2], s_brow_pts_r[2];
static lv_obj_t *s_uwu_l = NULL, *s_uwu_r = NULL, *s_cat_l = NULL, *s_cat_r = NULL;
static lv_point_t s_uwu_pts_l[3], s_uwu_pts_r[3];
static lv_obj_t *s_star_lv = NULL, *s_star_lh = NULL, *s_star_lc = NULL;
static lv_obj_t *s_star_rv = NULL, *s_star_rh = NULL, *s_star_rc = NULL;
static lv_obj_t *s_dizzy_lo = NULL, *s_dizzy_li = NULL, *s_dizzy_ro = NULL, *s_dizzy_ri = NULL;
static lv_obj_t *s_glass_l = NULL, *s_glass_r = NULL, *s_glass_bridge = NULL;
static lv_obj_t *s_glass_glint_l = NULL, *s_glass_glint_r = NULL, *s_smirk = NULL;
static lv_point_t s_glint_pts_l[2], s_glint_pts_r[2];
static lv_obj_t *s_tear_l = NULL, *s_tear_r = NULL;
static lv_obj_t *s_heart_ld = NULL, *s_heart_ll = NULL, *s_heart_lr = NULL;
static lv_obj_t *s_heart_rd = NULL, *s_heart_rl = NULL, *s_heart_rr = NULL;
static lv_obj_t *s_hp_band = NULL, *s_hp_l = NULL, *s_hp_r = NULL, *s_eq_bars[EQ_BAR_COUNT];
static lv_obj_t *s_code_gl_l = NULL, *s_code_gl_r = NULL, *s_code_bridge = NULL, *s_code_label = NULL;
static lv_obj_t *s_ghost_head = NULL, *s_ghost_body = NULL, *s_ghost_tail[3];
static lv_obj_t *s_ghost_eye_l = NULL, *s_ghost_eye_r = NULL, *s_ghost_mouth = NULL;
static lv_obj_t *s_teeth_box = NULL, *s_teeth_gaps[3];
static lv_obj_t *s_scan_visor = NULL, *s_scan_trail = NULL, *s_scan_beam = NULL, *s_scan_label = NULL;
static lv_obj_t *s_glitch_bars[3], *s_cyber_hud_top = NULL, *s_cyber_hud_bot = NULL;
static lv_obj_t *s_nr_ring_l = NULL, *s_nr_ring_ro = NULL, *s_nr_ring_ri = NULL, *s_nr_pupil = NULL;
static lv_obj_t *s_nr_cross_h = NULL, *s_nr_cross_v = NULL;
static lv_point_t s_nr_ch_pts[2], s_nr_cv_pts[2];
static lv_obj_t *s_hud_corners[4];
static lv_point_t s_hud_c_pts[4][3];
static lv_obj_t *s_od_core_l = NULL, *s_od_core_r = NULL, *s_od_gauge_l = NULL, *s_od_gauge_r = NULL;
static lv_obj_t *s_thought_dots[3];
static lv_obj_t *s_particle_a = NULL, *s_particle_b = NULL, *s_hint_label = NULL;

/* ---------------- 共享状态（主线程写 / LVGL 线程读） ---------------- */
static pet_ui_status_t s_status = {
    .power = true,
    .brightness = 60,
    .page = PET_PAGE_FACE,
    .face = -1,
    .ota_progress = -1,
};
static pet_ui_change_cb_t s_on_change = NULL;
static bool s_ui_ready = false;

typedef enum {
    EVT_NONE = 0,
    EVT_SINGLE_TAP,
    EVT_DOUBLE_TAP,
    EVT_TRIPLE_TAP,
    EVT_PET_START,
    EVT_PET_END,
    EVT_TOGGLE_AUTO,
    EVT_POKE_WHOA,
    EVT_POKE_DIZZY,
    EVT_POKE_LOVE,
} ui_evt_t;
static volatile ui_evt_t s_pending_evt = EVT_NONE;

/* LVGL 渲染内部状态 */
static face_phys_t s_face;
static pet_mood_t s_base_mood = MOOD_CYBER_GLITCH;
static pet_mood_t s_active_mood = MOOD_CYBER_GLITCH;
static pet_mood_t s_rendered_mood = (pet_mood_t)-1;
static volatile int s_reported_active_face = MOOD_CYBER_GLITCH;
static int s_last_applied_face_cfg = -999;
static bool s_auto_show = false;
static int64_t s_next_auto_ms = 0;

static float s_gaze_x = 0.0f, s_gaze_y = 0.0f;
static int64_t s_next_blink_ms = 0, s_next_gaze_ms = 0, s_next_yawn_ms = 0;
static int64_t s_temp_mood_until_ms = 0, s_blink_l_end_ms = 0, s_blink_r_end_ms = 0;
static int s_pending_double_blink = 0;
static int64_t s_yawn_end_ms = 0, s_hint_hide_ms = 0;
static int64_t s_next_glitch_ms = 0, s_glitch_end_ms = 0;
static bool s_last_glitch_state = false;
static uint32_t s_hud_corner_hex = 0xFFFFFFFF;
static int s_cur_bl_duty = -1;
static int s_shown_layer = -1; /* 0=face, 1=climate, 2=sys */
static portMUX_TYPE s_status_mux = portMUX_INITIALIZER_UNLOCKED;
static pet_voice_cb_t s_voice_cb = NULL;
static volatile pet_voice_state_t s_voice_state = PET_VOICE_IDLE;
static volatile int64_t s_voice_state_since = 0;

/* ---------------- LEDC PWM 背光控制 ---------------- */
static void backlight_init(void)
{
    ledc_timer_config_t tcfg = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_8_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 5000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&tcfg));

    ledc_channel_config_t ccfg = {
        .gpio_num = PIN_LCD_BLK,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .duty = 200,
        .hpoint = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&ccfg));
    s_cur_bl_duty = 200;
}

static void backlight_step(bool power, int bright_pct)
{
    int target = 0;
    if (power) {
        if (bright_pct < 5) bright_pct = 5;
        if (bright_pct > 100) bright_pct = 100;
        /* 人眼亮度曲线：5% 给 22 保证不黑屏，100% 给 255 */
        target = 18 + bright_pct * 237 / 100;
    }
    if (s_cur_bl_duty == target) return;
    int step = (target > s_cur_bl_duty) ? 24 : -24;
    if (abs(target - s_cur_bl_duty) <= 24) s_cur_bl_duty = target;
    else s_cur_bl_duty += step;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, (uint32_t)s_cur_bl_duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

/* ---------------- 工厂辅助 ---------------- */
static void set_label_if_changed(lv_obj_t *lbl, const char *txt)
{
    const char *cur = lv_label_get_text(lbl);
    if (!cur || strcmp(cur, txt) != 0) lv_label_set_text(lbl, txt);
}

static lv_obj_t *make_shape(lv_obj_t *parent, int w, int h, int radius, uint32_t hex)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(hex), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static lv_obj_t *make_line(lv_obj_t *parent, int width, uint32_t hex, bool rounded)
{
    lv_obj_t *l = lv_line_create(parent);
    lv_obj_set_style_line_width(l, width, 0);
    lv_obj_set_style_line_color(l, lv_color_hex(hex), 0);
    lv_obj_set_style_line_rounded(l, rounded, 0);
    lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
    return l;
}

static lv_obj_t *make_arc(lv_obj_t *parent, int size, int width, uint32_t hex, int start_deg, int end_deg)
{
    lv_obj_t *a = lv_arc_create(parent);
    lv_obj_set_size(a, size, size);
    lv_arc_set_bg_angles(a, 0, 360);
    lv_arc_set_angles(a, start_deg, end_deg);
    lv_obj_remove_style(a, NULL, LV_PART_KNOB);
    lv_obj_set_style_arc_opa(a, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_width(a, width, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(a, lv_color_hex(hex), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(a, true, LV_PART_INDICATOR);
    lv_obj_clear_flag(a, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(a, LV_OBJ_FLAG_HIDDEN);
    return a;
}

static void show_hint(const char *text, int64_t now_ms)
{
    set_label_if_changed(s_hint_label, text);
    lv_obj_set_style_opa(s_hint_label, LV_OPA_COVER, 0);
    s_hint_hide_ms = now_ms + 1700;
}

static void set_target_color(uint32_t hex)
{
    s_face.col_r.target = (float)((hex >> 16) & 0xFF);
    s_face.col_g.target = (float)((hex >> 8) & 0xFF);
    s_face.col_b.target = (float)(hex & 0xFF);
}

static void trigger_blink(bool left, bool right, int64_t now_ms, int dur_ms)
{
    if (left) s_blink_l_end_ms = now_ms + dur_ms;
    if (right) s_blink_r_end_ms = now_ms + dur_ms;
}

static void switch_mood(pet_mood_t mood, bool save_as_base, int64_t now_ms)
{
    if (save_as_base) s_base_mood = mood;
    s_active_mood = mood;
    if (mood < MOOD_COUNT) s_reported_active_face = (int)mood;
    s_gaze_x = 0.0f;
    s_gaze_y = 0.0f;
    s_yawn_end_ms = 0;
    show_hint(mood_name(mood), now_ms);

    if (mood == MOOD_SURPRISED) {
        s_temp_mood_until_ms = now_ms + 1300;
        s_face.L.cy.vel -= 5.5f; s_face.R.cy.vel -= 5.5f;
        s_face.L.w.vel  += 4.0f; s_face.R.w.vel  += 4.0f;
        s_face.L.h.vel  += 5.0f; s_face.R.h.vel  += 5.0f;
    } else if (mood == MOOD_DIZZY_TEMP) {
        s_temp_mood_until_ms = now_ms + 3000;
    } else if (mood == MOOD_HAPPY || mood == MOOD_PETTING || mood == MOOD_STARRY || mood == MOOD_HEART) {
        s_face.L.cy.vel -= 3.2f; s_face.R.cy.vel -= 3.2f;
    } else if (mood == MOOD_ANGRY || mood == MOOD_OVERDRIVE) {
        s_face.L.cy.vel += 2.8f; s_face.R.cy.vel += 2.8f;
    } else if (mood == MOOD_CYBER_GLITCH) {
        s_glitch_end_ms = now_ms + 260;
        s_next_glitch_ms = now_ms + 1100;
    }
}

/* 气候自动联动映射（与 ble-prov-mqtt mode=5 规则一致） */
static pet_mood_t climate_to_mood(const sensor_env_t *e)
{
    if (!e->aht_ok && !e->ens_ok) return MOOD_CYBER_GLITCH;
    if (e->aqi >= 4) return MOOD_OVERDRIVE;
    if (e->aqi == 3) return MOOD_CYBER_GLITCH;
    if (e->aht_ok) {
        if (e->humidity > 75.0f) return MOOD_SAD;
        if (e->humidity < 30.0f) return MOOD_DIZZY;
        if (e->temp < 18.0f)     return MOOD_FREEZING;
        if (e->temp > 28.0f)     return MOOD_ANGRY;
    }
    return MOOD_NORMAL;
}

static void place_heart(lv_obj_t *diamond, lv_obj_t *lobe_l, lv_obj_t *lobe_r,
                        int cx, int cy, int s, lv_color_t col)
{
    int half = s / 2;
    int off = (int)(s * 0.3535f);
    lv_obj_set_style_bg_color(diamond, col, 0);
    lv_obj_set_style_bg_color(lobe_l, col, 0);
    lv_obj_set_style_bg_color(lobe_r, col, 0);
    lv_obj_set_size(diamond, s, s);
    lv_obj_set_pos(diamond, cx - half, cy + 4 - half);
    lv_obj_set_style_transform_pivot_x(diamond, half, 0);
    lv_obj_set_style_transform_pivot_y(diamond, half, 0);
    lv_obj_set_style_transform_angle(diamond, 450, 0);
    lv_obj_set_size(lobe_l, s, s);
    lv_obj_set_pos(lobe_l, cx - off - half, cy + 4 - off - half);
    lv_obj_set_size(lobe_r, s, s);
    lv_obj_set_pos(lobe_r, cx + off - half, cy + 4 - off - half);
    lv_obj_clear_flag(diamond, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(lobe_l, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(lobe_r, LV_OBJ_FLAG_HIDDEN);
}

static void hide_special_overlays(void)
{
    lv_obj_add_flag(s_synth_sun, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < 4; i++) lv_obj_add_flag(s_synth_cuts[i], LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_synth_horizon, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < SYNTH_RAD_CNT; i++) lv_obj_add_flag(s_synth_rad[i], LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < SYNTH_H_CNT; i++)   lv_obj_add_flag(s_synth_hlines[i], LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_synth_tag, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < MATRIX_COLS; i++) {
        lv_obj_add_flag(s_mat_tail[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_mat_head[i], LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_add_flag(s_ghost_mag_l, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_ghost_mag_r, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_ghost_yel_l, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_ghost_yel_r, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_brow_l, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_brow_r, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_uwu_l, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_uwu_r, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_cat_l, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_cat_r, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_star_lv, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_star_lh, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_star_lc, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_star_rv, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_star_rh, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_star_rc, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_dizzy_lo, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_dizzy_li, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_dizzy_ro, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_dizzy_ri, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_glass_l, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_glass_r, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_glass_bridge, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_glass_glint_l, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_glass_glint_r, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_smirk, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_tear_l, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_tear_r, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_heart_ld, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_heart_ll, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_heart_lr, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_heart_rd, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_heart_rl, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_heart_rr, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_hp_band, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_hp_l, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_hp_r, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < EQ_BAR_COUNT; i++) lv_obj_add_flag(s_eq_bars[i], LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_code_gl_l, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_code_gl_r, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_code_bridge, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_code_label, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_ghost_head, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_ghost_body, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < 3; i++) lv_obj_add_flag(s_ghost_tail[i], LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_ghost_eye_l, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_ghost_eye_r, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_ghost_mouth, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_teeth_box, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < 3; i++) lv_obj_add_flag(s_teeth_gaps[i], LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_scan_visor, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_scan_trail, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_scan_beam, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_scan_label, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < 3; i++) lv_obj_add_flag(s_glitch_bars[i], LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_cyber_hud_top, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_cyber_hud_bot, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_nr_ring_l, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_nr_ring_ro, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_nr_ring_ri, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_nr_pupil, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_nr_cross_h, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_nr_cross_v, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < 4; i++) lv_obj_add_flag(s_hud_corners[i], LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_od_core_l, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_od_core_r, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_od_gauge_l, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_od_gauge_r, LV_OBJ_FLAG_HIDDEN);
    s_hud_corner_hex = 0xFFFFFFFF;
}

static void show_hud_corners(uint32_t hex)
{
    if (s_hud_corner_hex == hex) return;
    s_hud_corner_hex = hex;
    lv_color_t c = lv_color_hex(hex);
    for (int i = 0; i < 4; i++) {
        lv_obj_set_style_line_color(s_hud_corners[i], c, 0);
        lv_obj_clear_flag(s_hud_corners[i], LV_OBJ_FLAG_HIDDEN);
    }
}

/* ---------------- 页面切换（0=表情, 1=气候时钟, 2=系统覆盖） ---------------- */
static void show_layer(int layer)
{
    if (s_shown_layer == layer) return;
    s_shown_layer = layer;
    if (layer == 0) lv_obj_clear_flag(s_layer_face, LV_OBJ_FLAG_HIDDEN);
    else            lv_obj_add_flag(s_layer_face, LV_OBJ_FLAG_HIDDEN);
    if (layer == 1) lv_obj_clear_flag(s_layer_climate, LV_OBJ_FLAG_HIDDEN);
    else            lv_obj_add_flag(s_layer_climate, LV_OBJ_FLAG_HIDDEN);
    if (layer == 2) lv_obj_clear_flag(s_layer_sys, LV_OBJ_FLAG_HIDDEN);
    else            lv_obj_add_flag(s_layer_sys, LV_OBJ_FLAG_HIDDEN);
}

/* ---------------- 渲染赛博气候时钟页 ---------------- */
static void update_climate_page(const pet_ui_status_t *st)
{
    /* 北京时间（SNTP 同步前显示 --:--:--） */
    time_t tnow = time(NULL);
    struct tm tmv;
    localtime_r(&tnow, &tmv);
    char tbuf[32];
    if (tmv.tm_year + 1900 >= 2024) {
        snprintf(tbuf, sizeof(tbuf), "%02d:%02d:%02d  %02d-%02d",
                 tmv.tm_hour, tmv.tm_min, tmv.tm_sec, tmv.tm_mon + 1, tmv.tm_mday);
    } else {
        snprintf(tbuf, sizeof(tbuf), "SYNCING CLOCK...");
    }
    set_label_if_changed(s_cli_time, tbuf);

    /* 大号温度 + 舒适度标签 */
    char vbuf[32];
    if (st->env.aht_ok) snprintf(vbuf, sizeof(vbuf), "%.1f C", st->env.temp);
    else                snprintf(vbuf, sizeof(vbuf), "--.- C");
    set_label_if_changed(s_cli_temp, vbuf);

    const char *stat_txt = "COMFORT";
    uint32_t stat_col = 0x34C759;
    if (st->env.aqi >= 4)             { stat_txt = "AIR POOR // VENT"; stat_col = 0xFF003C; }
    else if (st->env.aqi == 3)        { stat_txt = "AIR MODERATE";     stat_col = 0xFF9500; }
    else if (st->env.humidity > 75.f) { stat_txt = "HUMID > 75%";      stat_col = 0xC084FC; }
    else if (st->env.aht_ok && st->env.humidity < 30.f) { stat_txt = "DRY < 30%"; stat_col = 0xFCEE0A; }
    else if (st->env.aht_ok && st->env.temp < 18.f)     { stat_txt = "COLD < 18C"; stat_col = 0x38BDF8; }
    else if (st->env.aht_ok && st->env.temp > 28.f)     { stat_txt = "HOT > 28C";  stat_col = 0xFF6B35; }
    static uint32_t s_last_stat_col = 0xFFFFFFFF;
    set_label_if_changed(s_cli_status, stat_txt);
    if (stat_col != s_last_stat_col) {
        s_last_stat_col = stat_col;
        lv_obj_set_style_text_color(s_cli_status, lv_color_hex(stat_col), 0);
    }

    /* 湿度 + AQI 环 + eCO2 / TVOC */
    if (st->env.aht_ok) snprintf(vbuf, sizeof(vbuf), "RH %.1f%%", st->env.humidity);
    else                snprintf(vbuf, sizeof(vbuf), "RH --%%");
    set_label_if_changed(s_cli_humi, vbuf);

    int aqi = st->env.aqi;
    int deg = (aqi >= 1 && aqi <= 5) ? (aqi * 72) : 36;
    uint32_t aqi_col = (aqi <= 1) ? 0x34C759 : (aqi == 2 ? 0xFCEE0A : (aqi == 3 ? 0xFF9500 : 0xFF003C));
    static int s_last_aqi_deg = -1;
    static uint32_t s_last_aqi_col = 0xFFFFFFFF;
    if (deg != s_last_aqi_deg) {
        s_last_aqi_deg = deg;
        lv_arc_set_angles(s_cli_aqi_arc, 0, deg);
    }
    if (aqi_col != s_last_aqi_col) {
        s_last_aqi_col = aqi_col;
        lv_obj_set_style_arc_color(s_cli_aqi_arc, lv_color_hex(aqi_col), LV_PART_INDICATOR);
        lv_obj_set_style_text_color(s_cli_aqi_val, lv_color_hex(aqi_col), 0);
    }
    if (aqi >= 1 && aqi <= 5) snprintf(vbuf, sizeof(vbuf), "AQI %d", aqi);
    else                      snprintf(vbuf, sizeof(vbuf), "WARM");
    set_label_if_changed(s_cli_aqi_val, vbuf);

    snprintf(vbuf, sizeof(vbuf), "CO2 %d  TVOC %d", (int)st->env.eco2, (int)st->env.tvoc);
    set_label_if_changed(s_cli_gas, vbuf);
}

/* ---------------- 渲染系统覆盖页（OTA / BLE 配网） ---------------- */
static void update_sys_page(const pet_ui_status_t *st, float sec)
{
    if (st->ota_progress >= 0) {
        int pct = st->ota_progress;
        if (pct > 100) pct = 100;
        lv_obj_clear_flag(s_sys_arc, LV_OBJ_FLAG_HIDDEN);
        lv_arc_set_rotation(s_sys_arc, 270);
        lv_arc_set_angles(s_sys_arc, 0, pct * 360 / 100);
        lv_obj_set_style_arc_color(s_sys_arc, lv_color_hex(0x00F0FF), LV_PART_INDICATOR);
        set_label_if_changed(s_sys_title, "OTA FIRMWARE");
        char b[16];
        snprintf(b, sizeof(b), "%d%%", pct);
        set_label_if_changed(s_sys_big, b);
        set_label_if_changed(s_sys_sub, pct >= 100 ? "VERIFYING ECDSA..." : "DO NOT UNPLUG");
    } else {
        /* BLE 配网引导 */
        lv_obj_clear_flag(s_sys_arc, LV_OBJ_FLAG_HIDDEN);
        lv_arc_set_angles(s_sys_arc, 0, 120);
        lv_arc_set_rotation(s_sys_arc, ((int)(sec * 180.0f)) % 360);
        lv_obj_set_style_arc_color(s_sys_arc, lv_color_hex(0xFCEE0A), LV_PART_INDICATOR);
        set_label_if_changed(s_sys_title, "BLE PROVISION");
        set_label_if_changed(s_sys_big, "ESP32-PROV");
        char b[64];
        snprintf(b, sizeof(b), "%s | ID:%s",
                 st->prov_stage[0] ? st->prov_stage : "WAITING APP...", st->dev_id);
        set_label_if_changed(s_sys_sub, b);
    }
}

/* ---------------- 30Hz 主渲染与物理节拍 ---------------- */
static void pet_ui_tick(lv_timer_t *t)
{
    (void)t;
    int64_t now = esp_timer_get_time() / 1000;
    float sec = (float)now * 0.001f;

    /* 1. 消费本地触摸 / 远程逗宠事件 */
    ui_evt_t evt = s_pending_evt;
    if (evt != EVT_NONE) {
        s_pending_evt = EVT_NONE;
        bool notify = false;
        switch (evt) {
        case EVT_SINGLE_TAP:
            s_auto_show = false;
            if (!s_status.power) {
                s_status.power = true;
                audio_set_muted(false);
                audio_play_sfx(AUDIO_SFX_WAKE);
                notify = true;
            } else if (s_status.page != PET_PAGE_FACE) {
                s_status.page = PET_PAGE_FACE;
                audio_play_sfx(AUDIO_SFX_TAP);
                notify = true;
            } else {
                int next = ((s_base_mood + 1) % MOOD_COUNT);
                s_status.face = next;
                s_last_applied_face_cfg = next;
                switch_mood((pet_mood_t)next, true, now);
                audio_play_sfx(AUDIO_SFX_TAP);
                notify = true;
            }
            break;
        case EVT_DOUBLE_TAP:
            s_auto_show = false;
            if (!s_status.power) { s_status.power = true; audio_set_muted(false); }
            s_status.page = (s_status.page == PET_PAGE_FACE) ? PET_PAGE_CLIMATE : PET_PAGE_FACE;
            audio_play_sfx(AUDIO_SFX_TAP);
            notify = true;
            break;
        case EVT_TRIPLE_TAP:
            s_auto_show = false;
            s_status.page = PET_PAGE_FACE;
            switch_mood(MOOD_DIZZY_TEMP, false, now);
            audio_play_sfx(AUDIO_SFX_DIZZY);
            break;
        case EVT_PET_START:
            s_auto_show = false;
            if (!s_status.power) { s_status.power = true; audio_set_muted(false); notify = true; }
            s_status.page = PET_PAGE_FACE;
            switch_mood(MOOD_PETTING, false, now);
            audio_play_sfx(AUDIO_SFX_LOVE);
            break;
        case EVT_PET_END:
            switch_mood(s_base_mood, false, now);
            break;
        case EVT_TOGGLE_AUTO:
            s_auto_show = !s_auto_show;
            s_next_auto_ms = now + 1800;
            audio_play_sfx(AUDIO_SFX_TAP);
            show_hint(s_auto_show ? "AUTO SHOW: ON" : "AUTO SHOW: OFF", now);
            break;
        case EVT_POKE_WHOA:
            s_status.page = PET_PAGE_FACE;
            switch_mood(MOOD_SURPRISED, false, now);
            audio_play_sfx(AUDIO_SFX_WHOA);
            break;
        case EVT_POKE_DIZZY:
            s_status.page = PET_PAGE_FACE;
            switch_mood(MOOD_DIZZY_TEMP, false, now);
            audio_play_sfx(AUDIO_SFX_DIZZY);
            break;
        case EVT_POKE_LOVE:
            s_status.page = PET_PAGE_FACE;
            s_temp_mood_until_ms = now + 2200;
            switch_mood(MOOD_PETTING, false, now);
            audio_play_sfx(AUDIO_SFX_LOVE);
            break;
        default:
            break;
        }
        if (notify && s_on_change) {
            s_on_change(s_status.power, s_status.page, s_status.face);
        }
    }

    /* 2. 背光 PWM 平滑过渡（OTA/配网/语音对话时强制亮屏） */
    bool speaking_now = audio_is_speaking();
    static bool s_was_speaking = false;
    if (speaking_now) {
        s_voice_state = PET_VOICE_SPEAKING;
        s_voice_state_since = now;
    } else if (s_was_speaking && s_voice_state == PET_VOICE_SPEAKING) {
        s_voice_state = PET_VOICE_IDLE;
    }
    s_was_speaking = speaking_now;
    if (s_voice_state == PET_VOICE_THINKING && (now - s_voice_state_since) > 20000) {
        s_voice_state = PET_VOICE_IDLE;
    }
    pet_voice_state_t vstate = s_voice_state;
    bool voice_force_face = (vstate == PET_VOICE_LISTENING || vstate == PET_VOICE_THINKING);

    bool sys_overlay = (s_status.ota_progress >= 0) || s_status.ble_prov_active;
    backlight_step((sys_overlay || voice_force_face || speaking_now) ? true : s_status.power, s_status.brightness);

    /* 在线状态微标（绿=MQTT在线，黄=Wi-Fi连上，红=离线；变化时才更新样式） */
    static uint32_t s_last_dot_col = 0xFFFFFFFF;
    uint32_t dot_col = s_status.mqtt_online ? 0x22C55E : (s_status.wifi_connected ? 0xFACC15 : 0xEF4444);
    if (dot_col != s_last_dot_col) {
        s_last_dot_col = dot_col;
        lv_obj_set_style_bg_color(s_status_dot, lv_color_hex(dot_col), 0);
    }

    /* 软关机且背光已完全熄灭时，跳过渲染进一步省电 */
    if (!sys_overlay && !voice_force_face && !speaking_now && !s_status.power && s_cur_bl_duty == 0) {
        return;
    }

    /* 3. 系统覆盖页优先（OTA / BLE 配网） */
    if (sys_overlay) {
        show_layer(2);
        update_sys_page(&s_status, sec);
        return;
    }

    /* 4. 赛博气候时钟页（录音/思考时临时切到表情声波页提供视觉反馈） */
    if (s_status.page == PET_PAGE_CLIMATE && !voice_force_face && !speaking_now) {
        show_layer(1);
        update_climate_page(&s_status);
        return;
    }

    /* 5. 表情 / 赛博朋克主页 */
    show_layer(0);

    /* 同步来自 MQTT desired 的 face 配置（-1=自动气候，0..20=固定指定） */
    if (s_status.face != s_last_applied_face_cfg) {
        s_last_applied_face_cfg = s_status.face;
        s_auto_show = false;
        if (s_status.face >= 0 && s_status.face < MOOD_COUNT) {
            switch_mood((pet_mood_t)s_status.face, true, now);
        } else {
            switch_mood(climate_to_mood(&s_status.env), true, now);
        }
    } else if (s_status.face < 0 && !s_auto_show && s_active_mood < MOOD_COUNT && !voice_force_face) {
        /* face == -1 时持续跟随真实环境自动切换情绪 */
        pet_mood_t auto_m = climate_to_mood(&s_status.env);
        if (auto_m != s_base_mood) {
            switch_mood(auto_m, true, now);
        }
    }

    bool thinking = vstate == PET_VOICE_THINKING;
    static bool was_thinking = false;
    static int64_t thought_start = 0;
    if (thinking && !was_thinking) {
        thought_start = now;
        lv_obj_set_style_opa(s_hint_label, LV_OPA_TRANSP, 0);
        s_hint_hide_ms = 0;
    }
    if (thinking || was_thinking) {
        for (int i = 0; i < 3; ++i) {
            lv_obj_t *dot = s_thought_dots[i];
            if (thinking) {
                float phase = ((now - thought_start) % 1200) / 1200.0f;
                float lift = fmaxf(0.0f, sinf((phase - i * 0.13f) * 6.2831853f));
                lv_obj_set_pos(dot, 157 + 12 * i, 48 - (int)(5 * lift));
                lv_obj_set_style_bg_opa(dot, (lv_opa_t)(95 + 160 * lift), 0);
                if (!was_thinking) lv_obj_clear_flag(dot, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }
    was_thinking = thinking;
    static bool s_voice_override_active = false;
    if (vstate == PET_VOICE_LISTENING) {
        s_active_mood = MOOD_MUSIC;
        s_voice_override_active = true;
        show_hint("MIC LISTENING...", now);
    } else if (vstate == PET_VOICE_THINKING) {
        s_active_mood = s_base_mood;
        s_voice_override_active = true;
    } else {
        if (s_voice_override_active) {
            s_voice_override_active = false;
            s_active_mood = s_base_mood;
        }
        if (vstate == PET_VOICE_SPEAKING) {
            show_hint("SPEAKING...", now);
        }
    }

    if (!voice_force_face && s_auto_show && s_active_mood < MOOD_COUNT && now >= s_next_auto_ms) {
        s_next_auto_ms = now + 4500;
        pet_mood_t next = (pet_mood_t)((s_base_mood + 1) % MOOD_COUNT);
        switch_mood(next, true, now);
    }

    if ((s_active_mood == MOOD_SURPRISED || s_active_mood == MOOD_DIZZY_TEMP ||
         (s_active_mood == MOOD_PETTING && s_temp_mood_until_ms > 0))
        && now >= s_temp_mood_until_ms) {
        s_temp_mood_until_ms = 0;
        s_active_mood = s_base_mood;
        trigger_blink(true, true, now, 130);
    }

    float breath = sinf(sec * 2.2f);
    float fast_bob = sinf(sec * 8.0f);
    s_face.stiffness = 0.28f;
    s_face.damping = 0.65f;

    float l_cx = 72.0f,  l_cy = 110.0f + breath * 2.2f;
    float r_cx = 168.0f, r_cy = 110.0f + breath * 2.2f;
    float l_w = 64.0f, l_h = 74.0f + breath * 1.6f, l_r = 26.0f;
    float r_w = 64.0f, r_h = 74.0f + breath * 1.6f, r_r = 26.0f;
    float l_top = 0.0f, r_top = 0.0f, l_bot = 0.0f, r_bot = 0.0f;
    float mw = 0.0f, mh = 0.0f, my = 158.0f, blush = 0.0f;
    uint32_t color = 0x9BE7FF;
    bool use_base_eyes = true;
    bool use_left_only = false;

    switch (s_active_mood) {
    case MOOD_NORMAL: {
        if (now >= s_next_blink_ms) {
            if (s_pending_double_blink > 0) {
                s_pending_double_blink = 0;
                trigger_blink(true, true, now, 120);
                s_next_blink_ms = now + 2600 + (esp_random() % 2400);
            } else {
                uint32_t roll = esp_random() % 10;
                if (roll == 0) {
                    bool lw_wink = (esp_random() & 1) != 0;
                    trigger_blink(lw_wink, !lw_wink, now, 220);
                    s_next_blink_ms = now + 2400 + (esp_random() % 2000);
                } else {
                    trigger_blink(true, true, now, 130);
                    if (roll <= 3) { s_pending_double_blink = 1; s_next_blink_ms = now + 240; }
                    else           { s_next_blink_ms = now + 2500 + (esp_random() % 2600); }
                }
            }
        }
        if (now >= s_next_gaze_ms) {
            s_next_gaze_ms = now + 2200 + (esp_random() % 2600);
            s_gaze_x = ((int)(esp_random() % 5) - 2) * 11.0f;
            s_gaze_y = ((int)(esp_random() % 3) - 1) * 9.0f;
        }
        float persp = s_gaze_x * 0.24f;
        l_cx += s_gaze_x; r_cx += s_gaze_x; l_cy += s_gaze_y; r_cy += s_gaze_y;
        l_w -= persp * 0.55f; l_h -= persp * 0.65f;
        r_w += persp * 0.55f; r_h += persp * 0.65f;
        break;
    }
    case MOOD_HAPPY: {
        float sway = sinf(sec * 3.4f) * 4.5f, hop = fabsf(sinf(sec * 3.4f)) * -6.0f;
        l_cx = 68.0f + sway; r_cx = 172.0f + sway; l_cy = 108.0f + hop; r_cy = 108.0f + hop;
        l_w = 80.0f; l_h = 62.0f; l_r = 40.0f; r_w = 80.0f; r_h = 62.0f; r_r = 40.0f;
        l_bot = 0.84f; r_bot = 0.84f; blush = 165.0f; color = 0x8CE8FF;
        break;
    }
    case MOOD_CURIOUS: {
        float tilt = sinf(sec * 1.8f) * 3.5f;
        l_cx = 74.0f; l_cy = 90.0f - tilt; r_cx = 166.0f; r_cy = 96.0f + tilt;
        l_w = 64.0f; l_h = 64.0f; l_r = 36.0f; r_w = 54.0f; r_h = 54.0f; r_r = 32.0f;
        mw = 36.0f + breath * 3.0f; mh = 32.0f + breath * 4.0f; my = 156.0f; color = 0xA5F3FC;
        break;
    }
    case MOOD_UWU: {
        use_base_eyes = false;
        float sway = sinf(sec * 3.8f) * 4.0f;
        l_cx = 68.0f + sway; r_cx = 172.0f + sway; l_cy = 104.0f + breath * 2.5f; r_cy = 104.0f + breath * 2.5f;
        blush = 215.0f; color = 0xFFB3D9;
        break;
    }
    case MOOD_STARRY: {
        use_base_eyes = false;
        l_cx = 70.0f; r_cx = 170.0f; l_cy = 108.0f + breath * 3.0f; r_cy = 108.0f + breath * 3.0f;
        blush = 110.0f; color = 0xFFD54F;
        break;
    }
    case MOOD_COOL: {
        use_base_eyes = false;
        float groove = sinf(sec * 2.6f) * 3.0f;
        l_cx = 70.0f; r_cx = 170.0f; l_cy = 104.0f + groove; r_cy = 104.0f + groove; color = 0x38BDF8;
        break;
    }
    case MOOD_SLEEPY: {
        s_face.stiffness = 0.14f; s_face.damping = 0.76f;
        if (now >= s_next_yawn_ms) { s_yawn_end_ms = now + 2200; s_next_yawn_ms = now + 7000 + (esp_random() % 4000); }
        bool yawning = (now < s_yawn_end_ms);
        l_cx = 70.0f; r_cx = 170.0f; l_cy = 114.0f + breath * 2.5f; r_cy = 114.0f + breath * 2.5f;
        l_w = 68.0f; l_h = 56.0f; l_r = 26.0f; r_w = 68.0f; r_h = 56.0f; r_r = 26.0f;
        if (yawning) { l_top = 0.72f; r_top = 0.72f; l_bot = 0.45f; r_bot = 0.45f; mw = 44.0f; mh = 46.0f; my = 168.0f; }
        else         { l_top = 0.54f + breath * 0.06f; r_top = 0.54f + breath * 0.06f; mw = 16.0f; mh = 10.0f; my = 166.0f; }
        color = 0x7DD3FC;
        break;
    }
    case MOOD_SAD: {
        s_face.stiffness = 0.16f; s_face.damping = 0.76f;
        float q = sinf(sec * 6.0f) * 1.2f;
        l_cx = 72.0f + q; r_cx = 168.0f - q; l_cy = 118.0f + breath * 2.0f; r_cy = 118.0f + breath * 2.0f;
        l_w = 64.0f; l_h = 66.0f; l_r = 30.0f; r_w = 64.0f; r_h = 66.0f; r_r = 30.0f; color = 0x60A5FA;
        break;
    }
    case MOOD_ANGRY: {
        float shake = sinf(sec * 24.0f) * 2.2f;
        l_cx = 72.0f + shake; r_cx = 168.0f + shake; l_cy = 116.0f; r_cy = 116.0f;
        l_w = 72.0f; l_h = 58.0f; l_r = 18.0f; r_w = 72.0f; r_h = 58.0f; r_r = 18.0f; color = 0xFF4D3D;
        break;
    }
    case MOOD_DIZZY:
    case MOOD_DIZZY_TEMP: {
        use_base_eyes = false;
        float ox = cosf(sec * 4.5f) * 7.0f, oy = sinf(sec * 4.5f) * 5.0f;
        l_cx = 70.0f + ox; r_cx = 170.0f + ox; l_cy = 104.0f + oy; r_cy = 104.0f - oy;
        mw = 26.0f + sinf(sec * 8.0f) * 4.0f; mh = 20.0f + cosf(sec * 8.0f) * 4.0f; my = 168.0f; color = 0xC084FC;
        break;
    }
    case MOOD_HEART: {
        use_base_eyes = false;
        float cyc = fmodf(sec, 1.05f);
        bool beat = (cyc < 0.14f) || (cyc > 0.22f && cyc < 0.34f);
        l_cx = 70.0f; r_cx = 170.0f; l_cy = 106.0f; r_cy = 106.0f;
        blush = beat ? 235.0f : 160.0f; color = beat ? 0xFF2E63 : 0xFF6B9D;
        break;
    }
    case MOOD_MUSIC: {
        float br = sec * 6.55f, sway = sinf(br) * 7.0f, nod = fabsf(sinf(br)) * -7.0f;
        l_cx = 76.0f + sway; r_cx = 164.0f + sway; l_cy = 104.0f + nod; r_cy = 104.0f + nod;
        l_w = 56.0f; l_h = 46.0f; l_r = 30.0f; r_w = 56.0f; r_h = 46.0f; r_r = 30.0f;
        l_bot = 0.86f; r_bot = 0.86f; color = 0x38BDF8;
        break;
    }
    case MOOD_CODING: {
        float lp = fmodf(sec * 0.85f, 1.0f);
        int li = ((int)(sec * 0.85f)) % 3;
        float sx = -12.0f + lp * 24.0f, sy = (float)(li - 1) * 4.5f;
        s_face.stiffness = 0.34f; s_face.damping = 0.70f;
        l_cx = 72.0f + sx; r_cx = 168.0f + sx; l_cy = 102.0f + sy; r_cy = 102.0f + sy;
        l_w = 42.0f; l_h = 34.0f; l_r = 12.0f; r_w = 42.0f; r_h = 34.0f; r_r = 12.0f; color = 0x4ADE80;
        break;
    }
    case MOOD_GHOST:    use_base_eyes = false; color = 0xA5F3FC; break;
    case MOOD_FREEZING: {
        float sh = sinf(sec * 42.0f) * 3.4f;
        l_cx = 72.0f + sh; r_cx = 168.0f + sh; l_cy = 104.0f; r_cy = 104.0f;
        l_w = 60.0f; l_h = 56.0f; l_r = 26.0f; r_w = 60.0f; r_h = 56.0f; r_r = 26.0f; color = 0xBAE6FD;
        break;
    }
    case MOOD_SCANNER:  use_base_eyes = false; color = 0x06B6D4; break;
    case MOOD_CYBER_GLITCH: {
        if (now >= s_next_glitch_ms) {
            s_glitch_end_ms = now + 140 + (esp_random() % 130);
            s_next_glitch_ms = s_glitch_end_ms + 750 + (esp_random() % 1100);
        }
        bool gl = (now < s_glitch_end_ms);
        s_face.stiffness = gl ? 0.55f : 0.28f; s_face.damping = gl ? 0.45f : 0.70f;
        float gx = gl ? (float)((int)(esp_random() % 19) - 9) : sinf(sec * 1.5f) * 5.0f;
        l_cx = 72.0f + gx; r_cx = 168.0f + gx; l_cy = 114.0f; r_cy = 114.0f;
        l_w = 70.0f; l_h = gl ? 26.0f : 42.0f; l_r = 6.0f;
        r_w = 70.0f; r_h = gl ? 48.0f : 42.0f; r_r = 6.0f;
        color = gl ? 0xFF0055 : 0x00F0FF;
        break;
    }
    case MOOD_NETRUNNER: {
        use_left_only = true;
        float sc = sinf(sec * 2.1f) * 6.0f;
        l_cx = 70.0f + sc; l_cy = 114.0f; l_w = 56.0f; l_h = 34.0f; l_r = 6.0f;
        r_cx = 168.0f + sc; r_cy = 114.0f; color = 0xFCEE0A;
        break;
    }
    case MOOD_SYNTHWAVE: use_base_eyes = false; color = 0xFF007F; break;
    case MOOD_OVERDRIVE: {
        float dash = sinf(sec * 4.2f) * 14.0f, vib = sinf(sec * 36.0f) * 2.0f;
        s_face.stiffness = 0.42f; s_face.damping = 0.58f;
        l_cx = 74.0f + dash + vib; r_cx = 166.0f + dash + vib; l_cy = 116.0f; r_cy = 116.0f;
        l_w = 72.0f; l_h = 46.0f; l_r = 8.0f; r_w = 72.0f; r_h = 46.0f; r_r = 8.0f; color = 0xFF003C;
        break;
    }
    case MOOD_MATRIX: {
        if (now >= s_next_blink_ms) { trigger_blink(true, true, now, 130); s_next_blink_ms = now + 3000 + (esp_random() % 2500); }
        float dr = sinf(sec * 1.4f) * 8.0f;
        l_cx = 74.0f + dr; r_cx = 166.0f + dr; l_cy = 114.0f; r_cy = 114.0f;
        l_w = 58.0f; l_h = 36.0f; l_r = 8.0f; r_w = 58.0f; r_h = 36.0f; r_r = 8.0f; color = 0x00FF66;
        break;
    }
    case MOOD_PETTING: {
        s_face.stiffness = 0.22f; s_face.damping = 0.62f;
        float px = sinf(sec * 5.0f) * 6.0f, py = cosf(sec * 10.0f) * 2.5f;
        l_cx = 68.0f + px; r_cx = 172.0f + px; l_cy = 106.0f + py; r_cy = 106.0f + py;
        l_w = 84.0f; l_h = 66.0f; l_r = 42.0f; r_w = 84.0f; r_h = 66.0f; r_r = 42.0f;
        l_bot = 0.92f; r_bot = 0.92f; blush = 235.0f; color = 0xFF9EC7;
        break;
    }
    case MOOD_SURPRISED: {
        s_face.stiffness = 0.38f; s_face.damping = 0.55f;
        float jt = fast_bob * 3.5f;
        l_cx = 70.0f + jt; r_cx = 170.0f - jt; l_cy = 96.0f; r_cy = 96.0f;
        l_w = 74.0f; l_h = 84.0f; l_r = 38.0f; r_w = 74.0f; r_h = 84.0f; r_r = 38.0f;
        mw = 30.0f; mh = 34.0f; my = 166.0f; color = 0xE0F7FF;
        break;
    }
    default: break;
    }

    if (use_base_eyes) {
        if (now < s_blink_l_end_ms) { l_h = 6.0f; l_w += 6.0f; l_r = 4.0f; }
        if (now < s_blink_r_end_ms) { r_h = 6.0f; r_w += 6.0f; r_r = 4.0f; }
    }

    s_face.L.cx.target = l_cx; s_face.L.cy.target = l_cy; s_face.L.w.target = l_w; s_face.L.h.target = l_h; s_face.L.r.target = l_r;
    s_face.L.top_lid.target = l_top; s_face.L.bot_smile.target = l_bot;
    s_face.R.cx.target = r_cx; s_face.R.cy.target = r_cy; s_face.R.w.target = r_w; s_face.R.h.target = r_h; s_face.R.r.target = r_r;
    s_face.R.top_lid.target = r_top; s_face.R.bot_smile.target = r_bot;
    s_face.mouth_w.target = mw; s_face.mouth_h.target = mh; s_face.mouth_y.target = my; s_face.blush_opa.target = blush;
    set_target_color(color);

    float k = s_face.stiffness, d = s_face.damping;
    float kh_l = (now < s_blink_l_end_ms) ? 0.55f : k;
    float kh_r = (now < s_blink_r_end_ms) ? 0.55f : k;
    spring_step(&s_face.L.cx, k, d); spring_step(&s_face.L.cy, k, d); spring_step(&s_face.L.w, k, d); spring_step(&s_face.L.h, kh_l, d); spring_step(&s_face.L.r, k, d);
    spring_step(&s_face.L.top_lid, 0.22f, 0.70f); spring_step(&s_face.L.bot_smile, 0.24f, 0.66f);
    spring_step(&s_face.R.cx, k, d); spring_step(&s_face.R.cy, k, d); spring_step(&s_face.R.w, k, d); spring_step(&s_face.R.h, kh_r, d); spring_step(&s_face.R.r, k, d);
    spring_step(&s_face.R.top_lid, 0.22f, 0.70f); spring_step(&s_face.R.bot_smile, 0.24f, 0.66f);
    spring_step(&s_face.mouth_w, 0.26f, 0.64f); spring_step(&s_face.mouth_h, 0.26f, 0.64f); spring_step(&s_face.mouth_y, 0.24f, 0.68f);
    spring_step(&s_face.blush_opa, 0.18f, 0.72f);
    spring_step(&s_face.col_r, 0.24f, 0.72f); spring_step(&s_face.col_g, 0.24f, 0.72f); spring_step(&s_face.col_b, 0.24f, 0.72f);

    lv_color_t cur_col = lv_color_make((uint8_t)clampf(s_face.col_r.val, 0, 255),
                                       (uint8_t)clampf(s_face.col_g.val, 0, 255),
                                       (uint8_t)clampf(s_face.col_b.val, 0, 255));

    bool mood_changed = (s_rendered_mood != s_active_mood);
    if (mood_changed) {
        hide_special_overlays();
        s_rendered_mood = s_active_mood;
        s_last_glitch_state = false;
    }

    int lw = (int)clampf(s_face.L.w.val, 6, 110), lh = (int)clampf(s_face.L.h.val, 4, 110);
    int lx = (int)(s_face.L.cx.val - lw * 0.5f),  ly = (int)(s_face.L.cy.val - lh * 0.5f);
    int rw = (int)clampf(s_face.R.w.val, 6, 110), rh = (int)clampf(s_face.R.h.val, 4, 110);
    int rx = (int)(s_face.R.cx.val - rw * 0.5f),  ry = (int)(s_face.R.cy.val - rh * 0.5f);

    if (use_base_eyes) {
        lv_obj_clear_flag(s_eye_l, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_color(s_eye_l, cur_col, 0);
        lv_obj_set_pos(s_eye_l, lx, ly); lv_obj_set_size(s_eye_l, lw, lh);
        lv_obj_set_style_radius(s_eye_l, (int)clampf(s_face.L.r.val, 2, 50), 0);

        if (!use_left_only) {
            lv_obj_clear_flag(s_eye_r, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_style_bg_color(s_eye_r, cur_col, 0);
            lv_obj_set_pos(s_eye_r, rx, ry); lv_obj_set_size(s_eye_r, rw, rh);
            lv_obj_set_style_radius(s_eye_r, (int)clampf(s_face.R.r.val, 2, 50), 0);
        } else {
            lv_obj_add_flag(s_eye_r, LV_OBJ_FLAG_HIDDEN);
        }

        int lth = (int)(clampf(s_face.L.top_lid.val, 0.0f, 1.0f) * lh);
        if (lth > 1) { lv_obj_clear_flag(s_mask_top_l, LV_OBJ_FLAG_HIDDEN); lv_obj_set_pos(s_mask_top_l, lx - 4, ly - 4); lv_obj_set_size(s_mask_top_l, lw + 8, lth + 4); }
        else         { lv_obj_add_flag(s_mask_top_l, LV_OBJ_FLAG_HIDDEN); }

        int rth = (!use_left_only) ? (int)(clampf(s_face.R.top_lid.val, 0.0f, 1.0f) * rh) : 0;
        if (rth > 1) { lv_obj_clear_flag(s_mask_top_r, LV_OBJ_FLAG_HIDDEN); lv_obj_set_pos(s_mask_top_r, rx - 4, ry - 4); lv_obj_set_size(s_mask_top_r, rw + 8, rth + 4); }
        else         { lv_obj_add_flag(s_mask_top_r, LV_OBJ_FLAG_HIDDEN); }

        float lb = clampf(s_face.L.bot_smile.val, 0.0f, 1.0f);
        if (lb > 0.03f) { lv_obj_clear_flag(s_mask_bot_l, LV_OBJ_FLAG_HIDDEN); lv_obj_set_pos(s_mask_bot_l, lx - 9, (int)(ly + lh + 6 - lb * (lh * 0.56f))); lv_obj_set_size(s_mask_bot_l, lw + 18, lh + 26); }
        else            { lv_obj_add_flag(s_mask_bot_l, LV_OBJ_FLAG_HIDDEN); }

        float rb = (!use_left_only) ? clampf(s_face.R.bot_smile.val, 0.0f, 1.0f) : 0.0f;
        if (rb > 0.03f) { lv_obj_clear_flag(s_mask_bot_r, LV_OBJ_FLAG_HIDDEN); lv_obj_set_pos(s_mask_bot_r, rx - 9, (int)(ry + rh + 6 - rb * (rh * 0.56f))); lv_obj_set_size(s_mask_bot_r, rw + 18, rh + 26); }
        else            { lv_obj_add_flag(s_mask_bot_r, LV_OBJ_FLAG_HIDDEN); }
    } else {
        lv_obj_add_flag(s_eye_l, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(s_eye_r, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_mask_top_l, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(s_mask_top_r, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_mask_bot_l, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(s_mask_bot_r, LV_OBJ_FLAG_HIDDEN);
    }

    /* 特殊装饰层 */
    if (s_active_mood == MOOD_ANGRY || s_active_mood == MOOD_OVERDRIVE) {
        s_brow_pts_l[0] = (lv_point_t){ (lv_coord_t)(lx - 10), (lv_coord_t)(ly - 12) };
        s_brow_pts_l[1] = (lv_point_t){ (lv_coord_t)(lx + lw + 10), (lv_coord_t)(ly + 22) };
        s_brow_pts_r[0] = (lv_point_t){ (lv_coord_t)(rx - 10), (lv_coord_t)(ry + 22) };
        s_brow_pts_r[1] = (lv_point_t){ (lv_coord_t)(rx + rw + 10), (lv_coord_t)(ry - 12) };
        lv_line_set_points(s_brow_l, s_brow_pts_l, 2);
        lv_line_set_points(s_brow_r, s_brow_pts_r, 2);
        lv_obj_clear_flag(s_brow_l, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_brow_r, LV_OBJ_FLAG_HIDDEN);

        if (s_active_mood == MOOD_OVERDRIVE) {
            int t1 = (int)(-cosf(sec * 4.2f) * 14.0f), t2 = t1 * 2;
            if (mood_changed) {
                lv_obj_set_style_bg_color(s_ghost_mag_l, lv_color_hex(0x00F0FF), 0);
                lv_obj_set_style_bg_color(s_ghost_mag_r, lv_color_hex(0x00F0FF), 0);
                lv_obj_set_style_bg_color(s_ghost_yel_l, lv_color_hex(0xFCEE0A), 0);
                lv_obj_set_style_bg_color(s_ghost_yel_r, lv_color_hex(0xFCEE0A), 0);
                lv_obj_clear_flag(s_ghost_mag_l, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_ghost_mag_r, LV_OBJ_FLAG_HIDDEN);
                lv_obj_clear_flag(s_ghost_yel_l, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_ghost_yel_r, LV_OBJ_FLAG_HIDDEN);
                lv_obj_clear_flag(s_od_core_l, LV_OBJ_FLAG_HIDDEN);   lv_obj_clear_flag(s_od_core_r, LV_OBJ_FLAG_HIDDEN);
                lv_obj_clear_flag(s_od_gauge_l, LV_OBJ_FLAG_HIDDEN);  lv_obj_clear_flag(s_od_gauge_r, LV_OBJ_FLAG_HIDDEN);
                show_hud_corners(0xFF003C);
                set_label_if_changed(s_cyber_hud_top, "SANDEVISTAN // MK.5");
                lv_obj_set_style_text_color(s_cyber_hud_top, lv_color_hex(0xFCEE0A), 0);
                lv_obj_clear_flag(s_cyber_hud_top, LV_OBJ_FLAG_HIDDEN);
                lv_obj_set_style_text_color(s_cyber_hud_bot, lv_color_hex(0xFF003C), 0);
                lv_obj_clear_flag(s_cyber_hud_bot, LV_OBJ_FLAG_HIDDEN);
            }
            lv_obj_set_size(s_ghost_mag_l, lw, lh); lv_obj_set_pos(s_ghost_mag_l, lx + t1, ly);
            lv_obj_set_size(s_ghost_mag_r, rw, rh); lv_obj_set_pos(s_ghost_mag_r, rx + t1, ry);
            lv_obj_set_size(s_ghost_yel_l, lw, lh); lv_obj_set_pos(s_ghost_yel_l, lx + t2, ly);
            lv_obj_set_size(s_ghost_yel_r, rw, rh); lv_obj_set_pos(s_ghost_yel_r, rx + t2, ry);
            lv_obj_set_pos(s_od_core_l, lx + lw / 2 - 14, ly + lh / 2 - 4);
            lv_obj_set_pos(s_od_core_r, rx + rw / 2 - 14, ry + rh / 2 - 4);
            int pct = 55 + (int)(45.0f * (0.5f + 0.5f * sinf(sec * 5.0f)));
            int span = pct * 90 / 100;
            lv_arc_set_angles(s_od_gauge_l, 180 - span / 2, 180 + span / 2);
            lv_arc_set_angles(s_od_gauge_r, 360 - span / 2, 360);
            lv_arc_set_rotation(s_od_gauge_r, span / 2);
            char buf[32];
            snprintf(buf, sizeof(buf), "OVERLOAD %d%%", pct);
            set_label_if_changed(s_cyber_hud_bot, buf);
        }
    } else if (s_active_mood == MOOD_SAD || s_active_mood == MOOD_FREEZING) {
        s_brow_pts_l[0] = (lv_point_t){ (lv_coord_t)(lx - 10), (lv_coord_t)(ly + 20) };
        s_brow_pts_l[1] = (lv_point_t){ (lv_coord_t)(lx + lw + 10), (lv_coord_t)(ly - 14) };
        s_brow_pts_r[0] = (lv_point_t){ (lv_coord_t)(rx - 10), (lv_coord_t)(ry - 14) };
        s_brow_pts_r[1] = (lv_point_t){ (lv_coord_t)(rx + rw + 10), (lv_coord_t)(ry + 20) };
        lv_line_set_points(s_brow_l, s_brow_pts_l, 2);
        lv_line_set_points(s_brow_r, s_brow_pts_r, 2);
        lv_obj_clear_flag(s_brow_l, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_brow_r, LV_OBJ_FLAG_HIDDEN);

        if (s_active_mood == MOOD_SAD) {
            float t1 = fmodf(sec * 0.55f, 1.0f), t2 = fmodf(sec * 0.55f + 0.45f, 1.0f);
            lv_obj_clear_flag(s_tear_l, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_tear_r, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_pos(s_tear_l, (int)(s_face.L.cx.val - 18), (int)(ly + lh - 4 + t1 * t1 * 68.0f));
            lv_obj_set_size(s_tear_l, 10, 12 + (int)(t1 * 8));
            lv_obj_set_style_bg_opa(s_tear_l, (lv_opa_t)clampf((1.0f - t1) * 255.0f, 0, 255), 0);
            lv_obj_set_pos(s_tear_r, (int)(s_face.R.cx.val + 10), (int)(ry + rh - 4 + t2 * t2 * 68.0f));
            lv_obj_set_size(s_tear_r, 10, 12 + (int)(t2 * 8));
            lv_obj_set_style_bg_opa(s_tear_r, (lv_opa_t)clampf((1.0f - t2) * 255.0f, 0, 255), 0);
        } else {
            int cx = 120 - 30 + (int)(sinf(sec * 42.0f) * 3.0f);
            int cy = 158 + (int)(sinf(sec * 36.0f) * 2.5f);
            int ch = 18 + (int)(fabsf(sinf(sec * 28.0f)) * 7.0f);
            lv_obj_set_pos(s_teeth_box, cx, cy); lv_obj_set_size(s_teeth_box, 60, ch);
            lv_obj_clear_flag(s_teeth_box, LV_OBJ_FLAG_HIDDEN);
            for (int i = 0; i < 3; i++) {
                lv_obj_set_pos(s_teeth_gaps[i], cx + 14 + i * 15, cy);
                lv_obj_set_size(s_teeth_gaps[i], 3, ch);
                lv_obj_clear_flag(s_teeth_gaps[i], LV_OBJ_FLAG_HIDDEN);
            }
        }
    } else if (s_active_mood == MOOD_UWU) {
        int lcx = (int)s_face.L.cx.val, lcy = (int)s_face.L.cy.val, rcx = (int)s_face.R.cx.val, rcy = (int)s_face.R.cy.val;
        s_uwu_pts_l[0] = (lv_point_t){ (lv_coord_t)(lcx - 24), (lv_coord_t)(lcy - 22) };
        s_uwu_pts_l[1] = (lv_point_t){ (lv_coord_t)(lcx + 20), (lv_coord_t)lcy };
        s_uwu_pts_l[2] = (lv_point_t){ (lv_coord_t)(lcx - 24), (lv_coord_t)(lcy + 22) };
        s_uwu_pts_r[0] = (lv_point_t){ (lv_coord_t)(rcx + 24), (lv_coord_t)(rcy - 22) };
        s_uwu_pts_r[1] = (lv_point_t){ (lv_coord_t)(rcx - 20), (lv_coord_t)rcy };
        s_uwu_pts_r[2] = (lv_point_t){ (lv_coord_t)(rcx + 24), (lv_coord_t)(rcy + 22) };
        lv_obj_set_style_line_color(s_uwu_l, cur_col, 0); lv_obj_set_style_line_color(s_uwu_r, cur_col, 0);
        lv_line_set_points(s_uwu_l, s_uwu_pts_l, 3); lv_line_set_points(s_uwu_r, s_uwu_pts_r, 3);
        lv_obj_clear_flag(s_uwu_l, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_uwu_r, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_arc_color(s_cat_l, cur_col, LV_PART_INDICATOR); lv_obj_set_style_arc_color(s_cat_r, cur_col, LV_PART_INDICATOR);
        lv_obj_set_pos(s_cat_l, 120 - 27, lcy + 34); lv_obj_set_pos(s_cat_r, 120 - 1, lcy + 34);
        lv_obj_clear_flag(s_cat_l, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_cat_r, LV_OBJ_FLAG_HIDDEN);
    } else if (s_active_mood == MOOD_STARRY) {
        float s1 = 1.0f + 0.16f * sinf(sec * 6.0f), s2 = 1.0f + 0.16f * sinf(sec * 6.0f + 1.4f);
        int lcx = (int)s_face.L.cx.val, lcy = (int)s_face.L.cy.val, rcx = (int)s_face.R.cx.val, rcy = (int)s_face.R.cy.val;
        int ll = (int)(74 * s1), lt = (int)(18 * s1), lm = (int)(32 * s1);
        int rl = (int)(74 * s2), rt = (int)(18 * s2), rm = (int)(32 * s2);
        lv_obj_set_size(s_star_lv, lt, ll); lv_obj_set_pos(s_star_lv, lcx - lt / 2, lcy - ll / 2);
        lv_obj_set_size(s_star_lh, ll, lt); lv_obj_set_pos(s_star_lh, lcx - ll / 2, lcy - lt / 2);
        lv_obj_set_size(s_star_lc, lm, lm); lv_obj_set_pos(s_star_lc, lcx - lm / 2, lcy - lm / 2);
        lv_obj_set_size(s_star_rv, rt, rl); lv_obj_set_pos(s_star_rv, rcx - rt / 2, rcy - rl / 2);
        lv_obj_set_size(s_star_rh, rl, rt); lv_obj_set_pos(s_star_rh, rcx - rl / 2, rcy - rt / 2);
        lv_obj_set_size(s_star_rc, rm, rm); lv_obj_set_pos(s_star_rc, rcx - rm / 2, rcy - rm / 2);
        if (mood_changed) {
            lv_obj_clear_flag(s_star_lv, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_star_lh, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_star_lc, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_star_rv, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_star_rh, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_star_rc, LV_OBJ_FLAG_HIDDEN);
        }
    } else if (s_active_mood == MOOD_DIZZY || s_active_mood == MOOD_DIZZY_TEMP) {
        int rcw = ((int)(sec * 420.0f)) % 360, rccw = 360 - (((int)(sec * 520.0f)) % 360);
        int lcx = (int)s_face.L.cx.val, lcy = (int)s_face.L.cy.val, rcx = (int)s_face.R.cx.val, rcy = (int)s_face.R.cy.val;
        lv_obj_set_pos(s_dizzy_lo, lcx - 38, lcy - 38); lv_arc_set_rotation(s_dizzy_lo, rcw);
        lv_obj_set_pos(s_dizzy_li, lcx - 21, lcy - 21); lv_arc_set_rotation(s_dizzy_li, rccw);
        lv_obj_set_pos(s_dizzy_ro, rcx - 38, rcy - 38); lv_arc_set_rotation(s_dizzy_ro, rccw);
        lv_obj_set_pos(s_dizzy_ri, rcx - 21, rcy - 21); lv_arc_set_rotation(s_dizzy_ri, rcw);
        if (mood_changed) {
            lv_obj_clear_flag(s_dizzy_lo, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_dizzy_li, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_dizzy_ro, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_dizzy_ri, LV_OBJ_FLAG_HIDDEN);
        }
    } else if (s_active_mood == MOOD_COOL) {
        int lcx = (int)s_face.L.cx.val, lcy = (int)s_face.L.cy.val, rcx = (int)s_face.R.cx.val, rcy = (int)s_face.R.cy.val;
        lv_obj_set_pos(s_glass_l, lcx - 46, lcy - 26); lv_obj_set_pos(s_glass_r, rcx - 46, rcy - 26);
        lv_obj_set_pos(s_glass_bridge, 120 - 10, lcy - 12); lv_obj_set_pos(s_smirk, 108, lcy + 40);
        if (mood_changed) {
            lv_obj_clear_flag(s_glass_l, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_glass_r, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_glass_bridge, LV_OBJ_FLAG_HIDDEN);
        }
        if (speaking_now) lv_obj_add_flag(s_smirk, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_clear_flag(s_smirk, LV_OBJ_FLAG_HIDDEN);
        float phase = fmodf(sec, 2.5f);
        if (phase < 0.65f) {
            int ox = (int)(-26 + (phase / 0.65f) * 54);
            s_glint_pts_l[0] = (lv_point_t){ (lv_coord_t)(lcx + ox - 8), (lv_coord_t)(lcy + 16) };
            s_glint_pts_l[1] = (lv_point_t){ (lv_coord_t)(lcx + ox + 10), (lv_coord_t)(lcy - 16) };
            s_glint_pts_r[0] = (lv_point_t){ (lv_coord_t)(rcx + ox - 8), (lv_coord_t)(rcy + 16) };
            s_glint_pts_r[1] = (lv_point_t){ (lv_coord_t)(rcx + ox + 10), (lv_coord_t)(rcy - 16) };
            lv_line_set_points(s_glass_glint_l, s_glint_pts_l, 2); lv_line_set_points(s_glass_glint_r, s_glint_pts_r, 2);
            lv_obj_clear_flag(s_glass_glint_l, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_glass_glint_r, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_glass_glint_l, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(s_glass_glint_r, LV_OBJ_FLAG_HIDDEN);
        }
    } else if (s_active_mood == MOOD_HEART) {
        float cyc = fmodf(sec, 1.05f), sc = 1.0f;
        if (cyc < 0.16f) sc = 1.0f + 0.24f * sinf(cyc / 0.16f * 3.14159f);
        else if (cyc > 0.22f && cyc < 0.36f) sc = 1.0f + 0.18f * sinf((cyc - 0.22f) / 0.14f * 3.14159f);
        int sz = (int)(38.0f * sc);
        place_heart(s_heart_ld, s_heart_ll, s_heart_lr, (int)s_face.L.cx.val, (int)s_face.L.cy.val, sz, cur_col);
        place_heart(s_heart_rd, s_heart_rl, s_heart_rr, (int)s_face.R.cx.val, (int)s_face.R.cy.val, sz, cur_col);
    } else if (s_active_mood == MOOD_MUSIC) {
        audio_mic_t mic = { 0 };
        audio_mic_get(&mic);
        float br = sec * 6.55f;
        int bob = mic.mic_ok ? -(int)(mic.level * 0.12f) : (int)(fabsf(sinf(br)) * -6.0f);
        lv_obj_set_pos(s_hp_band, 16, 16 + bob); lv_obj_set_pos(s_hp_l, 6, 82 + bob); lv_obj_set_pos(s_hp_r, 212, 82 + bob);
        if (mood_changed) {
            lv_obj_clear_flag(s_hp_band, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_hp_l, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_hp_r, LV_OBJ_FLAG_HIDDEN);
            for (int i = 0; i < EQ_BAR_COUNT; i++) lv_obj_clear_flag(s_eq_bars[i], LV_OBJ_FLAG_HIDDEN);
        }
        static const float fq[EQ_BAR_COUNT] = { 5.2f, 7.8f, 6.55f, 9.1f, 6.55f, 8.3f, 4.9f };
        static const float ph[EQ_BAR_COUNT] = { 0.0f, 1.1f, 2.3f, 0.6f, 1.9f, 3.1f, 0.4f };
        for (int i = 0; i < EQ_BAR_COUNT; i++) {
            int bh;
            if (mic.mic_ok) {
                /* 优先按 INMP441 真实 7 段频谱跳动，安静时保留轻微呼吸底噪 */
                int idle = 6 + (int)(fabsf(sinf(sec * fq[i] * 0.5f + ph[i])) * 5.0f);
                int live = 6 + ((int)mic.bands[i] * 48) / 100;
                bh = (live > idle) ? live : idle;
            } else {
                bh = 8 + (int)((0.5f * fabsf(sinf(sec * fq[i] + ph[i])) + 0.5f * fabsf(sinf(br + i * 0.55f))) * 42.0f);
            }
            lv_obj_set_size(s_eq_bars[i], 14, bh); lv_obj_set_pos(s_eq_bars[i], 42 + i * 24, 214 - bh);
        }
    } else if (s_active_mood == MOOD_CODING) {
        if (mood_changed) {
            lv_obj_set_pos(s_code_gl_l, 26, 66); lv_obj_set_pos(s_code_gl_r, 128, 66); lv_obj_set_pos(s_code_bridge, 110, 96);
            lv_obj_clear_flag(s_code_gl_l, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_code_gl_r, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_code_bridge, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_code_label, LV_OBJ_FLAG_HIDDEN);
        }
        set_label_if_changed(s_code_label, ((((int)(sec * 2.5f)) & 1) == 0) ? ">_ build ok|" : ">_ build ok ");
    } else if (s_active_mood == MOOD_GHOST) {
        float gx = 120.0f + sinf(sec * 1.9f) * 26.0f, gy = 114.0f + sinf(sec * 3.8f) * 12.0f, vx = cosf(sec * 1.9f) * 6.0f;
        int bx = (int)(gx - 48), by = (int)(gy - 52);
        lv_obj_set_pos(s_ghost_head, bx, by); lv_obj_set_pos(s_ghost_body, bx, by + 44);
        for (int i = 0; i < 3; i++) lv_obj_set_pos(s_ghost_tail[i], bx + i * 31, by + 78 + (int)(sinf(sec * 6.0f + i * 2.0f) * 4.5f));
        lv_obj_set_pos(s_ghost_eye_l, (int)(gx - 22 + vx), (int)(gy - 16));
        lv_obj_set_pos(s_ghost_eye_r, (int)(gx + 8 + vx), (int)(gy - 16));
        int ghost_open = speaking_now ? 3 + (int)(audio_speech_level() / 5) : 18;
        lv_obj_set_size(s_ghost_mouth, 14, ghost_open);
        lv_obj_set_pos(s_ghost_mouth, (int)(gx - 7 + vx), (int)(gy + 19 - ghost_open / 2));
        if (mood_changed) {
            lv_obj_clear_flag(s_ghost_head, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_ghost_body, LV_OBJ_FLAG_HIDDEN);
            for (int i = 0; i < 3; i++) lv_obj_clear_flag(s_ghost_tail[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_ghost_eye_l, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_ghost_eye_r, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_ghost_mouth, LV_OBJ_FLAG_HIDDEN);
        }
    } else if (s_active_mood == MOOD_SCANNER) {
        float sw = sinf(sec * 2.8f), pv = sinf((sec - 0.08f) * 2.8f);
        if (mood_changed) {
            lv_obj_clear_flag(s_scan_visor, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_scan_trail, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_scan_beam, LV_OBJ_FLAG_HIDDEN);  lv_obj_clear_flag(s_scan_label, LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_set_pos(s_scan_trail, 120 + (int)(pv * 74.0f) - 24, 86);
        lv_obj_set_pos(s_scan_beam,  120 + (int)(sw * 74.0f) - 12, 82);
        set_label_if_changed(s_scan_label, fabsf(sw) < 0.25f ? "[ TARGET LOCKED ]" : "SCANNING ENV...");
    } else if (s_active_mood == MOOD_CYBER_GLITCH) {
        bool gl = (now < s_glitch_end_ms);
        int split = gl ? (10 + (int)(esp_random() % 10)) : 4;
        int vy = gl ? ((int)(esp_random() % 9) - 4) : 0;
        if (mood_changed) {
            lv_obj_set_style_bg_color(s_ghost_mag_l, lv_color_hex(0xFF0055), 0);
            lv_obj_set_style_bg_color(s_ghost_mag_r, lv_color_hex(0xFF0055), 0);
            lv_obj_set_style_bg_color(s_ghost_yel_l, lv_color_hex(0xFCEE0A), 0);
            lv_obj_set_style_bg_color(s_ghost_yel_r, lv_color_hex(0xFCEE0A), 0);
            lv_obj_clear_flag(s_ghost_mag_l, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_ghost_mag_r, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_ghost_yel_l, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_ghost_yel_r, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_cyber_hud_top, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_cyber_hud_bot, LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_set_size(s_ghost_mag_l, lw, lh); lv_obj_set_pos(s_ghost_mag_l, lx - split, ly + vy);
        lv_obj_set_size(s_ghost_mag_r, rw, rh); lv_obj_set_pos(s_ghost_mag_r, rx - split, ry - vy);
        lv_obj_set_size(s_ghost_yel_l, lw, lh); lv_obj_set_pos(s_ghost_yel_l, lx + split, ly - vy);
        lv_obj_set_size(s_ghost_yel_r, rw, rh); lv_obj_set_pos(s_ghost_yel_r, rx + split, ry + vy);
        if (gl) {
            static const uint32_t bc[3] = { 0xFF0055, 0x00F0FF, 0xFCEE0A };
            for (int i = 0; i < 3; i++) {
                int bw = 70 + (int)(esp_random() % 150);
                lv_obj_set_style_bg_color(s_glitch_bars[i], lv_color_hex(bc[i]), 0);
                lv_obj_set_size(s_glitch_bars[i], bw, 3 + (int)(esp_random() % 5));
                lv_obj_set_pos(s_glitch_bars[i], (int)(esp_random() % (240 - bw)), 30 + (int)(esp_random() % 175));
                lv_obj_clear_flag(s_glitch_bars[i], LV_OBJ_FLAG_HIDDEN);
            }
        } else if (s_last_glitch_state) {
            for (int i = 0; i < 3; i++) lv_obj_add_flag(s_glitch_bars[i], LV_OBJ_FLAG_HIDDEN);
        }
        if (mood_changed || gl != s_last_glitch_state) {
            show_hud_corners(gl ? 0xFF0055 : 0x00F0FF);
            set_label_if_changed(s_cyber_hud_top, gl ? "ERR//0x9F_CORRUPT" : "CYBER.OS // v1.4");
            lv_obj_set_style_text_color(s_cyber_hud_top, lv_color_hex(gl ? 0xFF0055 : 0xFCEE0A), 0);
            set_label_if_changed(s_cyber_hud_bot, gl ? ">> SYNC_LOST <<" : "NEURAL LINK: OK");
            lv_obj_set_style_text_color(s_cyber_hud_bot, lv_color_hex(gl ? 0xFCEE0A : 0x00F0FF), 0);
        }
        s_last_glitch_state = gl;
    } else if (s_active_mood == MOOD_NETRUNNER) {
        int lcx = (int)s_face.L.cx.val, lcy = (int)s_face.L.cy.val, rcx = (int)s_face.R.cx.val, rcy = (int)s_face.R.cy.val;
        int rot1 = ((int)(sec * 160.0f)) % 360, rot2 = 360 - (((int)(sec * 240.0f)) % 360);
        lv_obj_set_pos(s_nr_ring_l, lcx - 40, lcy - 40);  lv_arc_set_rotation(s_nr_ring_l, rot1);
        lv_obj_set_pos(s_nr_ring_ro, rcx - 42, rcy - 42); lv_arc_set_rotation(s_nr_ring_ro, rot2);
        lv_obj_set_pos(s_nr_ring_ri, rcx - 26, rcy - 26); lv_arc_set_rotation(s_nr_ring_ri, rot1);
        s_nr_ch_pts[0] = (lv_point_t){ (lv_coord_t)(rcx - 46), (lv_coord_t)rcy };
        s_nr_ch_pts[1] = (lv_point_t){ (lv_coord_t)(rcx + 46), (lv_coord_t)rcy };
        s_nr_cv_pts[0] = (lv_point_t){ (lv_coord_t)rcx, (lv_coord_t)(rcy - 46) };
        s_nr_cv_pts[1] = (lv_point_t){ (lv_coord_t)rcx, (lv_coord_t)(rcy + 46) };
        lv_line_set_points(s_nr_cross_h, s_nr_ch_pts, 2); lv_line_set_points(s_nr_cross_v, s_nr_cv_pts, 2);
        int psz = 12 + (int)(fabsf(sinf(sec * 5.0f)) * 8.0f);
        lv_obj_set_size(s_nr_pupil, psz, psz); lv_obj_set_pos(s_nr_pupil, rcx - psz / 2, rcy - psz / 2);
        if (mood_changed) {
            lv_obj_clear_flag(s_nr_ring_l, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_nr_ring_ro, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_nr_ring_ri, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_nr_cross_h, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_nr_cross_v, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_nr_pupil, LV_OBJ_FLAG_HIDDEN);
            show_hud_corners(0xFCEE0A);
            set_label_if_changed(s_cyber_hud_top, "KIROSHI OPTICS MK.3");
            lv_obj_set_style_text_color(s_cyber_hud_top, lv_color_hex(0x00F0FF), 0);
            lv_obj_clear_flag(s_cyber_hud_top, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_cyber_hud_bot, LV_OBJ_FLAG_HIDDEN);
        }
        char bbuf[40];
        if (s_status.env.aht_ok) snprintf(bbuf, sizeof(bbuf), "%.1fC | AQI:%d | CO2:%d", s_status.env.temp, (int)s_status.env.aqi, (int)s_status.env.eco2);
        else                     snprintf(bbuf, sizeof(bbuf), "BREACH PROTOCOL %d%%", ((int)(sec * 18.0f)) % 101);
        set_label_if_changed(s_cyber_hud_bot, bbuf);
        lv_obj_set_style_text_color(s_cyber_hud_bot, lv_color_hex(0xFCEE0A), 0);
    } else if (s_active_mood == MOOD_SYNTHWAVE) {
        int sb = (int)(sinf(sec * 1.4f) * 3.0f);
        lv_obj_set_pos(s_synth_sun, 120 - 54, 24 + sb);
        if (mood_changed) {
            lv_obj_clear_flag(s_synth_sun, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_synth_horizon, LV_OBJ_FLAG_HIDDEN);
            for (int i = 0; i < SYNTH_RAD_CNT; i++) lv_obj_clear_flag(s_synth_rad[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_synth_tag, LV_OBJ_FLAG_HIDDEN);
        }
        static const int cut_y[4] = { 82, 95, 107, 118 }, cut_h[4] = { 3, 4, 5, 7 };
        for (int i = 0; i < 4; i++) {
            lv_obj_set_pos(s_synth_cuts[i], 58, cut_y[i] + sb); lv_obj_set_size(s_synth_cuts[i], 124, cut_h[i]);
            lv_obj_clear_flag(s_synth_cuts[i], LV_OBJ_FLAG_HIDDEN);
        }
        for (int i = 0; i < SYNTH_H_CNT; i++) {
            float depth = 1.0f + fmodf((float)(SYNTH_H_CNT - i) - fmodf(sec * 1.6f, (float)SYNTH_H_CNT) + (float)SYNTH_H_CNT, (float)SYNTH_H_CNT);
            int y = 132 + (int)(108.0f / (depth * 0.95f));
            if (y > 134 && y < 238) { lv_obj_set_pos(s_synth_hlines[i], 0, y); lv_obj_clear_flag(s_synth_hlines[i], LV_OBJ_FLAG_HIDDEN); }
            else                    { lv_obj_add_flag(s_synth_hlines[i], LV_OBJ_FLAG_HIDDEN); }
        }
    } else if (s_active_mood == MOOD_MATRIX) {
        static const float sp[MATRIX_COLS] = { 0.42f, 0.65f, 0.50f, 0.78f, 0.56f, 0.72f, 0.48f, 0.62f };
        static const float of[MATRIX_COLS] = { 0.10f, 0.45f, 0.80f, 0.25f, 0.60f, 0.05f, 0.35f, 0.70f };
        for (int i = 0; i < MATRIX_COLS; i++) {
            float p = fmodf(sec * sp[i] + of[i], 1.0f);
            int x = 14 + i * 30, hy = -10 + (int)(p * 260.0f), th = 42 + (i % 3) * 18;
            lv_obj_set_pos(s_mat_tail[i], x, hy - th); lv_obj_set_size(s_mat_tail[i], 4, th);
            lv_obj_set_pos(s_mat_head[i], x - 1, hy);
            if (mood_changed) { lv_obj_clear_flag(s_mat_tail[i], LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_mat_head[i], LV_OBJ_FLAG_HIDDEN); }
        }
        show_hud_corners(0x00FF66);
    }

    /* 腮红 / 通用嘴 / 粒子 / 底部提示 */
    int bo = (int)clampf(s_face.blush_opa.val, 0, 255);
    if (bo > 4) {
        lv_obj_clear_flag(s_blush_l, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_blush_r, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(s_blush_l, (int)(s_face.L.cx.val - 34), (int)(s_face.L.cy.val + 28));
        lv_obj_set_pos(s_blush_r, (int)(s_face.R.cx.val - 6),  (int)(s_face.R.cy.val + 28));
        lv_obj_set_style_bg_opa(s_blush_l, (lv_opa_t)bo, 0); lv_obj_set_style_bg_opa(s_blush_r, (lv_opa_t)bo, 0);
    } else {
        lv_obj_add_flag(s_blush_l, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(s_blush_r, LV_OBJ_FLAG_HIDDEN);
    }

    int m_w = (int)clampf(s_face.mouth_w.val, 0, 60), m_h = (int)clampf(s_face.mouth_h.val, 0, 60);
    if (speaking_now) {
        unsigned level = audio_speech_level();
        m_w = 30 - (int)(level / 10);
        m_h = 3 + (int)(level / 4);
    }
    if (s_active_mood != MOOD_GHOST && (speaking_now || (m_w > 6 && m_h > 6))) {
        int my_i = (int)((speaking_now ? 162.0f : s_face.mouth_y.val) - m_h * 0.5f);
        lv_obj_clear_flag(s_mouth, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_color(s_mouth, cur_col, 0);
        lv_obj_set_pos(s_mouth, 120 - m_w / 2, my_i); lv_obj_set_size(s_mouth, m_w, m_h);
        if (!speaking_now && s_active_mood == MOOD_CURIOUS) { lv_obj_clear_flag(s_mouth_cut, LV_OBJ_FLAG_HIDDEN); lv_obj_set_pos(s_mouth_cut, 120 - 7, my_i - 8); }
        else                               { lv_obj_add_flag(s_mouth_cut, LV_OBJ_FLAG_HIDDEN); }
    } else {
        lv_obj_add_flag(s_mouth, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(s_mouth_cut, LV_OBJ_FLAG_HIDDEN);
    }

    if (s_active_mood == MOOD_SLEEPY || s_active_mood == MOOD_PETTING || s_active_mood == MOOD_STARRY || s_active_mood == MOOD_HEART) {
        bool is_slp = (s_active_mood == MOOD_SLEEPY);
        float p1 = fmodf(sec * 0.45f, 1.0f), p2 = fmodf(sec * 0.45f + 0.5f, 1.0f);
        lv_obj_clear_flag(s_particle_a, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_particle_b, LV_OBJ_FLAG_HIDDEN);
        set_label_if_changed(s_particle_a, is_slp ? "z" : "*"); set_label_if_changed(s_particle_b, is_slp ? "Z" : "+");
        lv_obj_set_style_text_color(s_particle_a, cur_col, 0); lv_obj_set_style_text_color(s_particle_b, cur_col, 0);
        lv_obj_set_pos(s_particle_a, is_slp ? (int)(178 + p1 * 18) : (int)(26 + sinf(sec * 4.0f) * 8), (int)(64 - p1 * 42));
        lv_obj_set_pos(s_particle_b, is_slp ? (int)(192 + p2 * 16) : (int)(198 - sinf(sec * 4.0f) * 8), (int)(64 - p2 * 42));
        lv_obj_set_style_text_opa(s_particle_a, (lv_opa_t)clampf(sinf(p1 * 3.14159f) * 240.0f, 0, 255), 0);
        lv_obj_set_style_text_opa(s_particle_b, (lv_opa_t)clampf(sinf(p2 * 3.14159f) * 240.0f, 0, 255), 0);
    } else if (s_active_mood == MOOD_FREEZING) {
        float f1 = fmodf(sec * 0.40f, 1.0f), f2 = fmodf(sec * 0.40f + 0.5f, 1.0f);
        lv_obj_clear_flag(s_particle_a, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(s_particle_b, LV_OBJ_FLAG_HIDDEN);
        set_label_if_changed(s_particle_a, "*"); set_label_if_changed(s_particle_b, "*");
        lv_obj_set_style_text_color(s_particle_a, lv_color_hex(0xE0F2FE), 0);
        lv_obj_set_style_text_color(s_particle_b, lv_color_hex(0xBAE6FD), 0);
        lv_obj_set_pos(s_particle_a, (int)(36 + sinf(sec * 3.0f) * 12), (int)(10 + f1 * 190));
        lv_obj_set_pos(s_particle_b, (int)(192 + cosf(sec * 2.7f) * 12), (int)(10 + f2 * 190));
        lv_obj_set_style_text_opa(s_particle_a, (lv_opa_t)clampf(sinf(f1 * 3.14159f) * 240.0f, 0, 255), 0);
        lv_obj_set_style_text_opa(s_particle_b, (lv_opa_t)clampf(sinf(f2 * 3.14159f) * 240.0f, 0, 255), 0);
    } else if (s_active_mood == MOOD_ANGRY) {
        float beat = 0.5f + 0.5f * sinf(sec * 10.0f);
        lv_obj_clear_flag(s_particle_a, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(s_particle_b, LV_OBJ_FLAG_HIDDEN);
        set_label_if_changed(s_particle_a, "#");
        lv_obj_set_style_text_color(s_particle_a, lv_color_hex(0xFF4D3D), 0);
        lv_obj_set_pos(s_particle_a, 192, 26 - (int)(beat * 4));
        lv_obj_set_style_text_opa(s_particle_a, (lv_opa_t)(120 + (int)(beat * 135)), 0);
    } else {
        lv_obj_add_flag(s_particle_a, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(s_particle_b, LV_OBJ_FLAG_HIDDEN);
    }

    if (s_hint_hide_ms > 0 && now > s_hint_hide_ms) {
        int opa = 255 - (int)((now - s_hint_hide_ms) * 255 / 500);
        if (opa <= 0) { lv_obj_set_style_opa(s_hint_label, LV_OPA_TRANSP, 0); s_hint_hide_ms = 0; }
        else          { lv_obj_set_style_opa(s_hint_label, (lv_opa_t)opa, 0); }
    }
}

/* ---------------- 构建 3 个全屏容器 ---------------- */
static void build_all_layers(void)
{
    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    /* ---- Layer 0: 表情 / 赛博朋克页 ---- */
    s_layer_face = make_shape(scr, LCD_H_RES, LCD_V_RES, 0, 0x000000);

    s_synth_sun = make_shape(s_layer_face, 108, 108, LV_RADIUS_CIRCLE, 0xFCEE0A);
    lv_obj_set_style_bg_grad_color(s_synth_sun, lv_color_hex(0xFF007F), 0);
    lv_obj_set_style_bg_grad_dir(s_synth_sun, LV_GRAD_DIR_VER, 0);
    for (int i = 0; i < 4; i++) s_synth_cuts[i] = make_shape(s_layer_face, 124, 4, 0, 0x000000);
    s_synth_horizon = make_shape(s_layer_face, 240, 3, 0, 0x00F0FF);
    lv_obj_set_pos(s_synth_horizon, 0, 132);

    static const int top_x[SYNTH_RAD_CNT] = { 30, 60, 90, 120, 150, 180, 210 };
    static const int bot_x[SYNTH_RAD_CNT] = { -160, -70, 25, 120, 215, 310, 400 };
    for (int i = 0; i < SYNTH_RAD_CNT; i++) {
        s_synth_rad[i] = make_line(s_layer_face, 2, 0xD946EF, false);
        s_synth_rad_pts[i][0] = (lv_point_t){ (lv_coord_t)top_x[i], 134 };
        s_synth_rad_pts[i][1] = (lv_point_t){ (lv_coord_t)bot_x[i], 240 };
        lv_line_set_points(s_synth_rad[i], s_synth_rad_pts[i], 2);
    }
    for (int i = 0; i < SYNTH_H_CNT; i++) s_synth_hlines[i] = make_shape(s_layer_face, 240, 2, 0, 0xFF007F);
    s_synth_tag = lv_label_create(s_layer_face);
    lv_label_set_text(s_synth_tag, "2077");
    lv_obj_set_style_text_font(s_synth_tag, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_synth_tag, lv_color_hex(0x00F0FF), 0);
    lv_obj_align(s_synth_tag, LV_ALIGN_TOP_MID, 0, 6);

    for (int i = 0; i < MATRIX_COLS; i++) {
        s_mat_tail[i] = make_shape(s_layer_face, 4, 48, 2, 0x003314);
        lv_obj_set_style_bg_grad_color(s_mat_tail[i], lv_color_hex(0x00FF66), 0);
        lv_obj_set_style_bg_grad_dir(s_mat_tail[i], LV_GRAD_DIR_VER, 0);
        s_mat_head[i] = make_shape(s_layer_face, 6, 8, 2, 0xD1FAE5);
    }

    s_ghost_yel_l = make_shape(s_layer_face, 70, 42, 6, 0xFCEE0A);
    s_ghost_yel_r = make_shape(s_layer_face, 70, 42, 6, 0xFCEE0A);
    lv_obj_set_style_bg_opa(s_ghost_yel_l, 150, 0); lv_obj_set_style_bg_opa(s_ghost_yel_r, 150, 0);
    s_ghost_mag_l = make_shape(s_layer_face, 70, 42, 6, 0xFF0055);
    s_ghost_mag_r = make_shape(s_layer_face, 70, 42, 6, 0xFF0055);
    lv_obj_set_style_bg_opa(s_ghost_mag_l, 190, 0); lv_obj_set_style_bg_opa(s_ghost_mag_r, 190, 0);

    s_blush_l = make_shape(s_layer_face, 40, 20, LV_RADIUS_CIRCLE, 0xFF5C8D);
    s_blush_r = make_shape(s_layer_face, 40, 20, LV_RADIUS_CIRCLE, 0xFF5C8D);
    lv_obj_add_flag(s_blush_l, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(s_blush_r, LV_OBJ_FLAG_HIDDEN);

    s_eye_l = make_shape(s_layer_face, 64, 74, 26, 0x9BE7FF);
    s_eye_r = make_shape(s_layer_face, 64, 74, 26, 0x9BE7FF);
    s_mask_bot_l = make_shape(s_layer_face, 86, 92, LV_RADIUS_CIRCLE, 0x000000);
    s_mask_bot_r = make_shape(s_layer_face, 86, 92, LV_RADIUS_CIRCLE, 0x000000);
    s_mask_top_l = make_shape(s_layer_face, 72, 40, 0, 0x000000);
    s_mask_top_r = make_shape(s_layer_face, 72, 40, 0, 0x000000);
    s_brow_l = make_line(s_layer_face, 28, 0x000000, false);
    s_brow_r = make_line(s_layer_face, 28, 0x000000, false);

    s_uwu_l = make_line(s_layer_face, 12, 0xFFB3D9, true); s_uwu_r = make_line(s_layer_face, 12, 0xFFB3D9, true);
    s_cat_l = make_arc(s_layer_face, 28, 6, 0xFFB3D9, 20, 165); s_cat_r = make_arc(s_layer_face, 28, 6, 0xFFB3D9, 15, 160);

    s_star_lv = make_shape(s_layer_face, 18, 74, LV_RADIUS_CIRCLE, 0xFFD54F);
    s_star_lh = make_shape(s_layer_face, 74, 18, LV_RADIUS_CIRCLE, 0xFFD54F);
    s_star_lc = make_shape(s_layer_face, 32, 32, LV_RADIUS_CIRCLE, 0xFFF8DC);
    s_star_rv = make_shape(s_layer_face, 18, 74, LV_RADIUS_CIRCLE, 0xFFD54F);
    s_star_rh = make_shape(s_layer_face, 74, 18, LV_RADIUS_CIRCLE, 0xFFD54F);
    s_star_rc = make_shape(s_layer_face, 32, 32, LV_RADIUS_CIRCLE, 0xFFF8DC);

    s_dizzy_lo = make_arc(s_layer_face, 76, 8, 0xC084FC, 0, 265);
    s_dizzy_li = make_arc(s_layer_face, 42, 7, 0xE9D5FF, 0, 250);
    s_dizzy_ro = make_arc(s_layer_face, 76, 8, 0xC084FC, 0, 265);
    s_dizzy_ri = make_arc(s_layer_face, 42, 7, 0xE9D5FF, 0, 250);

    s_glass_l = make_shape(s_layer_face, 92, 54, 16, 0x0F172A);
    lv_obj_set_style_border_width(s_glass_l, 4, 0); lv_obj_set_style_border_color(s_glass_l, lv_color_hex(0x38BDF8), 0);
    s_glass_r = make_shape(s_layer_face, 92, 54, 16, 0x0F172A);
    lv_obj_set_style_border_width(s_glass_r, 4, 0); lv_obj_set_style_border_color(s_glass_r, lv_color_hex(0x38BDF8), 0);
    s_glass_bridge = make_shape(s_layer_face, 20, 7, 3, 0x38BDF8);
    s_glass_glint_l = make_line(s_layer_face, 6, 0xE0F2FE, true); s_glass_glint_r = make_line(s_layer_face, 6, 0xE0F2FE, true);
    s_smirk = make_arc(s_layer_face, 44, 6, 0x38BDF8, 15, 115);

    s_tear_l = make_shape(s_layer_face, 10, 14, LV_RADIUS_CIRCLE, 0x93C5FD);
    s_tear_r = make_shape(s_layer_face, 10, 14, LV_RADIUS_CIRCLE, 0x93C5FD);

    s_heart_ld = make_shape(s_layer_face, 38, 38, 0, 0xFF4D79);
    s_heart_ll = make_shape(s_layer_face, 38, 38, LV_RADIUS_CIRCLE, 0xFF4D79);
    s_heart_lr = make_shape(s_layer_face, 38, 38, LV_RADIUS_CIRCLE, 0xFF4D79);
    s_heart_rd = make_shape(s_layer_face, 38, 38, 0, 0xFF4D79);
    s_heart_rl = make_shape(s_layer_face, 38, 38, LV_RADIUS_CIRCLE, 0xFF4D79);
    s_heart_rr = make_shape(s_layer_face, 38, 38, LV_RADIUS_CIRCLE, 0xFF4D79);

    s_hp_band = make_arc(s_layer_face, 208, 11, 0xA855F7, 192, 348);
    s_hp_l = make_shape(s_layer_face, 22, 64, 11, 0xC084FC);
    s_hp_r = make_shape(s_layer_face, 22, 64, 11, 0xC084FC);
    static const uint32_t eq_c[EQ_BAR_COUNT] = { 0x22D3EE, 0x38BDF8, 0x60A5FA, 0x818CF8, 0xA855F7, 0xE879F9, 0xF472B6 };
    for (int i = 0; i < EQ_BAR_COUNT; i++) s_eq_bars[i] = make_shape(s_layer_face, 14, 20, 6, eq_c[i]);

    s_code_gl_l = make_shape(s_layer_face, 86, 70, 12, 0x000000);
    lv_obj_set_style_bg_opa(s_code_gl_l, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_code_gl_l, 4, 0); lv_obj_set_style_border_color(s_code_gl_l, lv_color_hex(0x22C55E), 0);
    s_code_gl_r = make_shape(s_layer_face, 86, 70, 12, 0x000000);
    lv_obj_set_style_bg_opa(s_code_gl_r, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_code_gl_r, 4, 0); lv_obj_set_style_border_color(s_code_gl_r, lv_color_hex(0x22C55E), 0);
    s_code_bridge = make_shape(s_layer_face, 20, 5, 2, 0x22C55E);
    s_code_label = lv_label_create(s_layer_face);
    lv_obj_set_style_text_font(s_code_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_code_label, lv_color_hex(0x4ADE80), 0);
    lv_obj_align(s_code_label, LV_ALIGN_BOTTOM_MID, 0, -48);

    s_ghost_head = make_shape(s_layer_face, 96, 96, LV_RADIUS_CIRCLE, 0xE0F7FF);
    s_ghost_body = make_shape(s_layer_face, 96, 52, 6, 0xE0F7FF);
    for (int i = 0; i < 3; i++) s_ghost_tail[i] = make_shape(s_layer_face, 34, 34, LV_RADIUS_CIRCLE, 0xE0F7FF);
    s_ghost_eye_l = make_shape(s_layer_face, 14, 22, LV_RADIUS_CIRCLE, 0x0F172A);
    s_ghost_eye_r = make_shape(s_layer_face, 14, 22, LV_RADIUS_CIRCLE, 0x0F172A);
    s_ghost_mouth = make_shape(s_layer_face, 14, 18, LV_RADIUS_CIRCLE, 0x0F172A);

    s_teeth_box = make_shape(s_layer_face, 60, 20, 8, 0xE0F2FE);
    for (int i = 0; i < 3; i++) s_teeth_gaps[i] = make_shape(s_layer_face, 3, 20, 0, 0x0284C7);

    s_scan_visor = make_shape(s_layer_face, 204, 68, 22, 0x071521);
    lv_obj_set_pos(s_scan_visor, 18, 74);
    lv_obj_set_style_border_width(s_scan_visor, 3, 0); lv_obj_set_style_border_color(s_scan_visor, lv_color_hex(0x06B6D4), 0);
    s_scan_trail = make_shape(s_layer_face, 48, 44, 14, 0xFF2E63); lv_obj_set_style_bg_opa(s_scan_trail, 95, 0);
    s_scan_beam = make_shape(s_layer_face, 24, 52, 10, 0xFF4D6D);
    s_scan_label = lv_label_create(s_layer_face);
    lv_obj_set_style_text_font(s_scan_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_scan_label, lv_color_hex(0x22D3EE), 0);
    lv_obj_align(s_scan_label, LV_ALIGN_BOTTOM_MID, 0, -52);

    s_od_core_l = make_shape(s_layer_face, 28, 12, 5, 0xFFF5F5);
    s_od_core_r = make_shape(s_layer_face, 28, 12, 5, 0xFFF5F5);
    s_od_gauge_l = make_arc(s_layer_face, 224, 6, 0xFCEE0A, 135, 225); lv_obj_set_pos(s_od_gauge_l, 8, 8);
    s_od_gauge_r = make_arc(s_layer_face, 224, 6, 0x00F0FF, 315, 360); lv_obj_set_pos(s_od_gauge_r, 8, 8);

    s_nr_ring_l  = make_arc(s_layer_face, 80, 4, 0x00F0FF, 0, 210);
    s_nr_ring_ro = make_arc(s_layer_face, 84, 5, 0xFF0055, 0, 250);
    s_nr_ring_ri = make_arc(s_layer_face, 52, 4, 0x00F0FF, 0, 220);
    s_nr_cross_h = make_line(s_layer_face, 2, 0xFF0055, false);
    s_nr_cross_v = make_line(s_layer_face, 2, 0xFF0055, false);
    s_nr_pupil   = make_shape(s_layer_face, 14, 14, LV_RADIUS_CIRCLE, 0xFF0055);

    s_hud_c_pts[0][0] = (lv_point_t){ 10, 32 };  s_hud_c_pts[0][1] = (lv_point_t){ 10, 10 };  s_hud_c_pts[0][2] = (lv_point_t){ 32, 10 };
    s_hud_c_pts[1][0] = (lv_point_t){ 208, 10 }; s_hud_c_pts[1][1] = (lv_point_t){ 230, 10 }; s_hud_c_pts[1][2] = (lv_point_t){ 230, 32 };
    s_hud_c_pts[2][0] = (lv_point_t){ 10, 208 }; s_hud_c_pts[2][1] = (lv_point_t){ 10, 230 }; s_hud_c_pts[2][2] = (lv_point_t){ 32, 230 };
    s_hud_c_pts[3][0] = (lv_point_t){ 208, 230 };s_hud_c_pts[3][1] = (lv_point_t){ 230, 230 };s_hud_c_pts[3][2] = (lv_point_t){ 230, 208 };
    for (int i = 0; i < 4; i++) {
        s_hud_corners[i] = make_line(s_layer_face, 3, 0xFCEE0A, false);
        lv_line_set_points(s_hud_corners[i], s_hud_c_pts[i], 3);
    }
    for (int i = 0; i < 3; i++) s_glitch_bars[i] = make_shape(s_layer_face, 120, 4, 0, 0xFF0055);

    s_cyber_hud_top = lv_label_create(s_layer_face);
    lv_obj_set_style_text_font(s_cyber_hud_top, &lv_font_montserrat_14, 0);
    lv_obj_align(s_cyber_hud_top, LV_ALIGN_TOP_MID, 0, 16);

    s_cyber_hud_bot = lv_label_create(s_layer_face);
    lv_obj_set_style_text_font(s_cyber_hud_bot, &lv_font_montserrat_14, 0);
    lv_obj_align(s_cyber_hud_bot, LV_ALIGN_BOTTOM_MID, 0, -36);

    s_mouth = make_shape(s_layer_face, 34, 32, LV_RADIUS_CIRCLE, 0xA5F3FC);
    s_mouth_cut = make_shape(s_layer_face, 14, 16, LV_RADIUS_CIRCLE, 0x000000);
    lv_obj_add_flag(s_mouth, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(s_mouth_cut, LV_OBJ_FLAG_HIDDEN);

    s_particle_a = lv_label_create(s_layer_face); lv_obj_set_style_text_font(s_particle_a, &lv_font_montserrat_20, 0); lv_obj_add_flag(s_particle_a, LV_OBJ_FLAG_HIDDEN);
    s_particle_b = lv_label_create(s_layer_face); lv_obj_set_style_text_font(s_particle_b, &lv_font_montserrat_20, 0); lv_obj_add_flag(s_particle_b, LV_OBJ_FLAG_HIDDEN);

    for (int i = 0; i < 3; ++i) {
        s_thought_dots[i] = make_shape(s_layer_face, 7, 7, LV_RADIUS_CIRCLE, 0xA5F3FC);
        lv_obj_add_flag(s_thought_dots[i], LV_OBJ_FLAG_HIDDEN);
    }
    s_hint_label = lv_label_create(s_layer_face);
    lv_obj_set_style_text_font(s_hint_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_hint_label, lv_color_hex(0x64748B), 0);
    lv_obj_align(s_hint_label, LV_ALIGN_BOTTOM_MID, 0, -12);

    /* ---- Layer 1: 赛博气候时钟页 ---- */
    s_layer_climate = make_shape(scr, LCD_H_RES, LCD_V_RES, 0, 0x000000);
    memcpy(s_cli_c_pts, s_hud_c_pts, sizeof(s_cli_c_pts));
    for (int i = 0; i < 4; i++) {
        s_cli_corners[i] = make_line(s_layer_climate, 3, 0x00F0FF, false);
        lv_line_set_points(s_cli_corners[i], s_cli_c_pts[i], 3);
        lv_obj_clear_flag(s_cli_corners[i], LV_OBJ_FLAG_HIDDEN);
    }
    s_cli_time = lv_label_create(s_layer_climate);
    lv_obj_set_style_text_font(s_cli_time, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_cli_time, lv_color_hex(0xFCEE0A), 0);
    lv_obj_align(s_cli_time, LV_ALIGN_TOP_MID, 0, 22);

    s_cli_temp = lv_label_create(s_layer_climate);
    lv_obj_set_style_text_font(s_cli_temp, &lv_font_montserrat_36, 0);
    lv_obj_set_style_text_color(s_cli_temp, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(s_cli_temp, LV_ALIGN_TOP_MID, 0, 58);

    s_cli_status = lv_label_create(s_layer_climate);
    lv_obj_set_style_text_font(s_cli_status, &lv_font_montserrat_14, 0);
    lv_obj_align(s_cli_status, LV_ALIGN_TOP_MID, 0, 106);

    s_cli_humi = lv_label_create(s_layer_climate);
    lv_obj_set_style_text_font(s_cli_humi, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_cli_humi, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_pos(s_cli_humi, 22, 146);

    s_cli_aqi_arc = make_arc(s_layer_climate, 64, 6, 0x34C759, 0, 72);
    lv_obj_set_style_arc_opa(s_cli_aqi_arc, 45, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_cli_aqi_arc, 6, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_cli_aqi_arc, lv_color_hex(0x334155), LV_PART_MAIN);
    lv_arc_set_rotation(s_cli_aqi_arc, 270);
    lv_obj_set_pos(s_cli_aqi_arc, 154, 128);
    lv_obj_clear_flag(s_cli_aqi_arc, LV_OBJ_FLAG_HIDDEN);

    s_cli_aqi_val = lv_label_create(s_layer_climate);
    lv_obj_set_style_text_font(s_cli_aqi_val, &lv_font_montserrat_14, 0);
    lv_obj_align_to(s_cli_aqi_val, s_cli_aqi_arc, LV_ALIGN_CENTER, 0, 0);

    s_cli_gas = lv_label_create(s_layer_climate);
    lv_obj_set_style_text_font(s_cli_gas, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_cli_gas, lv_color_hex(0x94A3B8), 0);
    lv_obj_align(s_cli_gas, LV_ALIGN_BOTTOM_MID, 0, -18);
    lv_obj_add_flag(s_layer_climate, LV_OBJ_FLAG_HIDDEN);

    /* ---- Layer 2: 系统覆盖页（BLE 配网 / OTA 进度） ---- */
    s_layer_sys = make_shape(scr, LCD_H_RES, LCD_V_RES, 0, 0x000000);
    s_sys_arc = make_arc(s_layer_sys, 176, 8, 0x00F0FF, 0, 120);
    lv_obj_set_style_arc_opa(s_sys_arc, 40, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_sys_arc, 8, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_sys_arc, lv_color_hex(0x1E293B), LV_PART_MAIN);
    lv_obj_center(s_sys_arc);
    lv_obj_clear_flag(s_sys_arc, LV_OBJ_FLAG_HIDDEN);

    s_sys_title = lv_label_create(s_layer_sys);
    lv_obj_set_style_text_font(s_sys_title, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_sys_title, lv_color_hex(0x00F0FF), 0);
    lv_obj_align(s_sys_title, LV_ALIGN_CENTER, 0, -34);

    s_sys_big = lv_label_create(s_layer_sys);
    lv_obj_set_style_text_font(s_sys_big, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_sys_big, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(s_sys_big, LV_ALIGN_CENTER, 0, 4);

    s_sys_sub = lv_label_create(s_layer_sys);
    lv_obj_set_style_text_font(s_sys_sub, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_sys_sub, lv_color_hex(0xFCEE0A), 0);
    lv_obj_align(s_sys_sub, LV_ALIGN_BOTTOM_MID, 0, -16);
    lv_obj_add_flag(s_layer_sys, LV_OBJ_FLAG_HIDDEN);

    /* 右上角 6px 在线状态微标（置顶） */
    s_status_dot = make_shape(scr, 6, 6, LV_RADIUS_CIRCLE, 0xEF4444);
    lv_obj_set_pos(s_status_dot, 224, 10);

    hide_special_overlays();
    s_rendered_mood = (pet_mood_t)-1;

    spring_init(&s_face.L.cx, 72);  spring_init(&s_face.L.cy, 110);
    spring_init(&s_face.L.w,  64);  spring_init(&s_face.L.h,  4);
    spring_init(&s_face.L.r,  26);  spring_init(&s_face.L.top_lid, 0); spring_init(&s_face.L.bot_smile, 0);
    spring_init(&s_face.R.cx, 168); spring_init(&s_face.R.cy, 110);
    spring_init(&s_face.R.w,  64);  spring_init(&s_face.R.h,  4);
    spring_init(&s_face.R.r,  26);  spring_init(&s_face.R.top_lid, 0); spring_init(&s_face.R.bot_smile, 0);
    spring_init(&s_face.mouth_w, 0); spring_init(&s_face.mouth_h, 0); spring_init(&s_face.mouth_y, 158);
    spring_init(&s_face.blush_opa, 0);
    spring_init(&s_face.col_r, 0x00); spring_init(&s_face.col_g, 0xF0); spring_init(&s_face.col_b, 0xFF);

    int64_t now = esp_timer_get_time() / 1000;
    s_next_blink_ms = now + 2200; s_next_gaze_ms = now + 1800; s_next_yawn_ms = now + 4500;
    switch_mood(MOOD_CYBER_GLITCH, true, now);

    lv_timer_create(pet_ui_tick, 33, NULL);
}

/* ---------------- 公共接口实现 ---------------- */
void pet_ui_init(pet_ui_change_cb_t on_change)
{
    s_on_change = on_change;

    /* TTP223 触摸引脚（含 GPIO7 3.3V 供电兼容） */
    gpio_config_t vcc_cfg = { .pin_bit_mask = 1ULL << PIN_TOUCH_VCC, .mode = GPIO_MODE_OUTPUT };
    gpio_config(&vcc_cfg);
    gpio_set_level(PIN_TOUCH_VCC, 1);

    gpio_config_t sig_cfg = {
        .pin_bit_mask = 1ULL << PIN_TOUCH_SIG,
        .mode = GPIO_MODE_INPUT,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .pull_up_en = GPIO_PULLUP_DISABLE,
    };
    gpio_config(&sig_cfg);

    backlight_init();

    spi_bus_config_t bus_cfg = {
        .sclk_io_num = PIN_LCD_SCLK,
        .mosi_io_num = PIN_LCD_MOSI,
        .miso_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = LCD_H_RES * 24 * sizeof(uint16_t),
    };
    if (spi_bus_initialize(LCD_HOST, &bus_cfg, SPI_DMA_CH_AUTO) != ESP_OK) {
        ESP_LOGE(TAG, "spi init failed");
        return;
    }

    esp_lcd_panel_io_handle_t io = NULL;
    esp_lcd_panel_io_spi_config_t io_cfg = {
        .dc_gpio_num = PIN_LCD_DC,
        .cs_gpio_num = PIN_LCD_CS,
        .pclk_hz = LCD_PIXEL_CLK,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = 10,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST, &io_cfg, &io));

    esp_lcd_panel_handle_t panel = NULL;
    esp_lcd_panel_dev_config_t pcfg = {
        .reset_gpio_num = PIN_LCD_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(io, &pcfg, &panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, true));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));

    /* LVGL 绑在 CPU1，240x24 双 DMA 缓冲仅占 ~23KB，为 BLE/Wi-Fi/MQTTS 留足内存 */
    lvgl_port_cfg_t lcfg = ESP_LVGL_PORT_INIT_CONFIG();
    lcfg.task_affinity = 1;
    ESP_ERROR_CHECK(lvgl_port_init(&lcfg));

    const lvgl_port_display_cfg_t dcfg = {
        .io_handle = io,
        .panel_handle = panel,
        .buffer_size = LCD_H_RES * 24,
        .double_buffer = true,
        .hres = LCD_H_RES,
        .vres = LCD_V_RES,
        .monochrome = false,
        .rotation = { .swap_xy = false, .mirror_x = false, .mirror_y = false },
        .flags = { .buff_dma = true },
    };
    lv_disp_t *disp = lvgl_port_add_disp(&dcfg);
    assert(disp != NULL);

    if (lvgl_port_lock(0)) {
        build_all_layers();
        lvgl_port_unlock();
    }
    s_ui_ready = true;
    ESP_LOGI(TAG, "ST7789 + LVGL(CPU1, 23KB buf) + PWM BLK ready!");
}

void pet_ui_set_voice_cb(pet_voice_cb_t cb)
{
    s_voice_cb = cb;
}

void pet_ui_set_voice_state(pet_voice_state_t st)
{
    s_voice_state = st;
    s_voice_state_since = esp_timer_get_time() / 1000;
}

void pet_ui_sync_status(const pet_ui_status_t *st)
{
    if (!st) return;
    taskENTER_CRITICAL(&s_status_mux);
    s_status = *st;
    taskEXIT_CRITICAL(&s_status_mux);
}

void pet_ui_poke(pet_poke_t poke)
{
    if (!s_ui_ready) return;
    if (poke == PET_POKE_SURPRISED) s_pending_evt = EVT_POKE_WHOA;
    else if (poke == PET_POKE_DIZZY) s_pending_evt = EVT_POKE_DIZZY;
    else s_pending_evt = EVT_POKE_LOVE;
}

void pet_ui_toggle_auto_show(void)
{
    if (!s_ui_ready) return;
    s_pending_evt = EVT_TOGGLE_AUTO;
}

int pet_ui_get_active_face(void)
{
    return s_reported_active_face;
}

void pet_ui_poll_touch(int64_t now_ms)
{
    if (!s_ui_ready) return;
    static bool last_touch = false;
    static bool petting = false;
    static int64_t down_ms = 0;
    static int64_t pending_tap_ms = 0;
    static int tap_count = 0;

    bool touch = (gpio_get_level(PIN_TOUCH_SIG) == 1);
    if (touch && !last_touch) {
        down_ms = now_ms;
        if (s_voice_cb) s_voice_cb(VOICE_TOUCH_DOWN);
    } else if (touch && !petting && (now_ms - down_ms) >= 400) {
        petting = true;
        tap_count = 0;
        pending_tap_ms = 0;
        if (s_voice_cb) s_voice_cb(VOICE_TOUCH_HOLD);
        else s_pending_evt = EVT_PET_START;
    } else if (!touch && last_touch) {
        if (!petting && s_voice_cb) s_voice_cb(VOICE_TOUCH_CANCEL);
        if (petting) {
            petting = false;
            if (s_voice_cb) s_voice_cb(VOICE_TOUCH_RELEASE);
            else s_pending_evt = EVT_PET_END;
        } else if ((now_ms - down_ms) >= 25) {
            tap_count++;
            pending_tap_ms = now_ms;
        }
    }
    last_touch = touch;

    if (tap_count >= 3) {
        tap_count = 0;
        pending_tap_ms = 0;
        s_pending_evt = EVT_TRIPLE_TAP;
    } else if (tap_count > 0 && (now_ms - pending_tap_ms) >= 300) {
        int taps = tap_count;
        tap_count = 0;
        pending_tap_ms = 0;
        s_pending_evt = (taps == 2) ? EVT_DOUBLE_TAP : EVT_SINGLE_TAP;
    }
}
