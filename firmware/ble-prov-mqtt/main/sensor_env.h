#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    float temp;
    float humidity;
    uint16_t tvoc;
    uint16_t eco2;
    uint8_t aqi;
    bool aht_ok;
    bool ens_ok;
} sensor_env_t;

/* 初始化 I2C(SCL=GPIO5, SDA=GPIO8) 并启动后台异步采集任务（不阻塞主循环） */
void sensor_env_start(void);

/* 线程安全读取最新环境数据快照 */
void sensor_env_get(sensor_env_t *out);
