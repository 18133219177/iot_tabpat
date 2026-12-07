# ESP32 AI 语音桌宠

Android 客户端支持 BLE 配网、MQTT 设备控制、多会话聊天和记忆管理。ESP32-S3 支持按键录音、中文语音播报与嘴型动画。

- android/ — Kotlin 与 Jetpack Compose 客户端
- firmware/ble-prov-mqtt/ — ESP-IDF 固件
- ai-gateway/ — 对话、识别、语音合成调度与 SQLite 记忆存储
- local-tts/ — 本地中文合成服务，模型和第三方运行环境需单独准备

## 本地配置

在客户端 MqttManager.kt 和固件 main.c 中替换 MQTT 示例地址、账号和密码。运行网关前配置 MQTT_HOST、MQTT_USER 和 MQTT_PASS 环境变量；按需复制 ai-gateway/.env.example 为 .env 并填写模型服务密钥。启动脚本中的本机依赖路径需按安装位置调整。自行签署 OTA 固件时请配置自己的密钥对及对应的固件验签公钥。
