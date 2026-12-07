# ESP32 AI 语音桌宠

Android 客户端支持 BLE 配网、MQTT 设备控制、多会话聊天和记忆管理。ESP32-S3 支持按键录音、中文语音播报与嘴型动画。

## 桌宠实拍

| 桌宠原型 · 眼镜表情 | 按住说话 · 聆听状态 |
| :---: | :---: |
| ![面包板上的桌宠原型，屏幕显示蓝色眼镜和笑脸，前方是扬声器](docs/photos/desk-pet.jpg) | ![录音时屏幕显示耳机表情和 MIC LISTENING 提示](docs/photos/listening.jpg) |

## App 功能预览

### 设备与桌宠控制

| 设备首页 | 屏幕表情 | 灯光控制 |
| :---: | :---: | :---: |
| <img src="docs/screenshots/device-overview.png" width="240" alt="设备概览中的环境指标、待机开关和功能入口"> | <img src="docs/screenshots/device-expressions.png" width="240" alt="选择桌宠表情、触发摸头互动或启用环境联动"> | <img src="docs/screenshots/device-lighting.png" width="240" alt="调节亮度、选择灯光颜色和切换呼吸场景"> |

这组三张截图来自 Android 模拟器。演示设备处于离线状态，首页显示的是初始读数。

### 聊天与个性化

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
