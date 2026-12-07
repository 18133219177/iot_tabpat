#include "sensor_env.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_log.h"

#define TAG "ENV"

#define I2C_SCL_GPIO   GPIO_NUM_5
#define I2C_SDA_GPIO   GPIO_NUM_8
#define AHT21_ADDR     0x38
#define ENS160_ADDR    0x53
#define I2C_TIMEOUT_MS 100

static i2c_master_bus_handle_t s_bus = NULL;
static i2c_master_dev_handle_t s_aht = NULL;
static i2c_master_dev_handle_t s_ens = NULL;
static SemaphoreHandle_t s_lock = NULL;
static sensor_env_t s_data = { 0 };

static uint8_t aht21_crc8(const uint8_t *buf, int len)
{
    uint8_t crc = 0xFF;
    for (int i = 0; i < len; i++) {
        crc ^= buf[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

static bool aht21_read(float *temp, float *humi)
{
    if (!s_aht) return false;
    uint8_t cmd[3] = { 0xAC, 0x33, 0x00 };
    if (i2c_master_transmit(s_aht, cmd, sizeof(cmd), I2C_TIMEOUT_MS) != ESP_OK) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(85));
    uint8_t raw[7] = { 0 };
    if (i2c_master_receive(s_aht, raw, sizeof(raw), I2C_TIMEOUT_MS) != ESP_OK) {
        return false;
    }
    if (raw[0] & 0x80) return false; /* 仍在忙 */
    if (aht21_crc8(raw, 6) != raw[6]) return false;

    uint32_t hum_raw  = ((uint32_t)raw[1] << 12) | ((uint32_t)raw[2] << 4) | (raw[3] >> 4);
    uint32_t temp_raw = (((uint32_t)(raw[3] & 0x0F)) << 16) | ((uint32_t)raw[4] << 8) | raw[5];
    *humi = (float)hum_raw / 1048576.0f * 100.0f;
    *temp = (float)temp_raw / 1048576.0f * 200.0f - 50.0f;
    return true;
}

/* 将 AHT21 实测温湿度写回 ENS160 补偿寄存器，提升 TVOC/eCO2 精度 */
static void ens160_write_compensation(float temp_c, float rh_pct)
{
    if (!s_ens) return;
    if (temp_c < -40.0f || temp_c > 85.0f || rh_pct < 0.0f || rh_pct > 100.0f) return;
    uint16_t t_in = (uint16_t)((temp_c + 273.15f) * 64.0f);
    uint16_t h_in = (uint16_t)(rh_pct * 512.0f);
    uint8_t payload[5] = {
        0x13, /* REG_TEMP_IN (followed by 0x15 REG_RH_IN) */
        (uint8_t)(t_in & 0xFF), (uint8_t)(t_in >> 8),
        (uint8_t)(h_in & 0xFF), (uint8_t)(h_in >> 8),
    };
    i2c_master_transmit(s_ens, payload, sizeof(payload), I2C_TIMEOUT_MS);
}

static bool ens160_read(uint16_t *tvoc, uint16_t *eco2, uint8_t *aqi)
{
    if (!s_ens) return false;
    uint8_t reg = 0x20, status = 0;
    if (i2c_master_transmit_receive(s_ens, &reg, 1, &status, 1, I2C_TIMEOUT_MS) != ESP_OK) {
        return false;
    }
    /* bit1 = NEWDAT，bit0 = NEWGPR；兼容仅检查 bit1/bit0 */
    if ((status & 0x03) == 0) return false;

    uint8_t buf[2] = { 0 };
    reg = 0x21;
    if (i2c_master_transmit_receive(s_ens, &reg, 1, buf, 1, I2C_TIMEOUT_MS) == ESP_OK) {
        *aqi = buf[0] & 0x07;
    }
    reg = 0x22; /* DATA_TVOC (0x22..0x23) */
    if (i2c_master_transmit_receive(s_ens, &reg, 1, buf, 2, I2C_TIMEOUT_MS) == ESP_OK) {
        *tvoc = (uint16_t)(buf[0] | (buf[1] << 8));
    }
    reg = 0x24; /* DATA_ECO2 (0x24..0x25) */
    if (i2c_master_transmit_receive(s_ens, &reg, 1, buf, 2, I2C_TIMEOUT_MS) == ESP_OK) {
        *eco2 = (uint16_t)(buf[0] | (buf[1] << 8));
    }
    return true;
}

static void sensor_task(void *arg)
{
    (void)arg;
    /* 上电留 100ms 稳定时间 */
    vTaskDelay(pdMS_TO_TICKS(100));

    /* AHT21 校准检查 */
    if (s_aht) {
        uint8_t st = 0;
        if (i2c_master_receive(s_aht, &st, 1, I2C_TIMEOUT_MS) == ESP_OK && !(st & 0x08)) {
            uint8_t init_cmd[3] = { 0xBE, 0x08, 0x00 };
            i2c_master_transmit(s_aht, init_cmd, sizeof(init_cmd), I2C_TIMEOUT_MS);
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
    /* ENS160 设标准运行模式（OPMODE=0x02） */
    if (s_ens) {
        uint8_t opmode[2] = { 0x10, 0x02 };
        i2c_master_transmit(s_ens, opmode, sizeof(opmode), I2C_TIMEOUT_MS);
    }

    while (true) {
        float t = 0.0f, h = 0.0f;
        uint16_t tvoc = 0, eco2 = 0;
        uint8_t aqi = 0;

        bool aht_ok = aht21_read(&t, &h);
        if (aht_ok) {
            ens160_write_compensation(t, h);
        }
        bool ens_ok = ens160_read(&tvoc, &eco2, &aqi);

        if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(50)) == pdTRUE) {
            if (aht_ok) {
                s_data.temp = t;
                s_data.humidity = h;
                s_data.aht_ok = true;
            }
            if (ens_ok) {
                s_data.tvoc = tvoc;
                s_data.eco2 = eco2;
                s_data.aqi = aqi;
                s_data.ens_ok = true;
            }
            xSemaphoreGive(s_lock);
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

void sensor_env_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    i2c_master_bus_config_t bus_cfg = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = I2C_NUM_0,
        .scl_io_num = I2C_SCL_GPIO,
        .sda_io_num = I2C_SDA_GPIO,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    if (i2c_new_master_bus(&bus_cfg, &s_bus) != ESP_OK) {
        ESP_LOGE(TAG, "i2c bus init failed (SCL=%d SDA=%d)", I2C_SCL_GPIO, I2C_SDA_GPIO);
        return;
    }

    i2c_device_config_t aht_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = AHT21_ADDR,
        .scl_speed_hz = 100000,
    };
    i2c_master_bus_add_device(s_bus, &aht_cfg, &s_aht);

    uint8_t ens_addr = ENS160_ADDR;
    if (i2c_master_probe(s_bus, ENS160_ADDR, 50) != ESP_OK &&
        i2c_master_probe(s_bus, 0x52, 50) == ESP_OK) {
        ens_addr = 0x52;
    }
    i2c_device_config_t ens_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = ens_addr,
        .scl_speed_hz = 100000,
    };
    i2c_master_bus_add_device(s_bus, &ens_cfg, &s_ens);

    ESP_LOGI(TAG, "async sensor task starting (SCL=%d SDA=%d AHT=0x%02X ENS=0x%02X)",
             I2C_SCL_GPIO, I2C_SDA_GPIO, AHT21_ADDR, ens_addr);
    xTaskCreatePinnedToCore(sensor_task, "sensor_env", 3072, NULL, 2, NULL, 0);
}

void sensor_env_get(sensor_env_t *out)
{
    if (!out) return;
    if (s_lock && xSemaphoreTake(s_lock, pdMS_TO_TICKS(20)) == pdTRUE) {
        *out = s_data;
        xSemaphoreGive(s_lock);
    } else {
        *out = s_data;
    }
}
