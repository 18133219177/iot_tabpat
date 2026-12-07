# ESP32 AI 语音桌宠

Android 客户端支持 BLE 配网、MQTT 设备控制、多会话聊天和记忆管理。ESP32-S3 支持按键录音、中文语音播报与嘴型动画。

## App 实机截图

| 开始对话 | 查询房间环境 | 自定义桌宠 |
| :---: | :---: | :---: |
| <img src="docs/screenshots/chat-home.png" width="240" alt="聊天首页，提供看看房间、陪我专注和和你聊聊三个入口"> | <img src="docs/screenshots/environment-chat.png" width="240" alt="桌宠回复房间温湿度和空气质量，界面提供停止播报按钮"> | <img src="docs/screenshots/voice-settings.png" width="240" alt="深色模式下设置伙伴名称、外观和说话语气"> |

## 项目结构

- android/ — Kotlin 与 Jetpack Compose 客户端
- firmware/ble-prov-mqtt/ — ESP-IDF 固件
- ai-gateway/ — 对话、识别、语音合成调度与 SQLite 记忆存储
- local-tts/ — 本地中文合成服务，模型和第三方运行环境需单独准备

## 本地配置

在客户端 MqttManager.kt 和固件 main.c 中替换 MQTT 示例地址、账号和密码。运行网关前配置 MQTT_HOST、MQTT_USER 和 MQTT_PASS 环境变量；按需复制 ai-gateway/.env.example 为 .env 并填写模型服务密钥。启动脚本中的本机依赖路径需按安装位置调整。自行签署 OTA 固件时请配置自己的密钥对及对应的固件验签公钥。
