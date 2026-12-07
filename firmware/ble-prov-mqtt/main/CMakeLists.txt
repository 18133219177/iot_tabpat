idf_component_register(SRCS "main.c" "sensor_env.c" "pet_ui.c" "audio_io.c" "tts_audio.c" "tts_stream.c" "mic_audio.c"
                       INCLUDE_DIRS "."
                       REQUIRES mqtt bt esp_wifi esp_netif esp_event esp_timer esp_system esp_hw_support esp_driver_gpio esp_driver_ledc esp_driver_rmt esp_driver_i2c esp_driver_i2s esp_driver_spi esp_lcd nvs_flash app_update esp_http_client json mbedtls esp_lvgl_port lvgl)
