package com.example.esp32prov.ble

    enum class ProvisioningStage(val label: String) {
        IDLE("待开始"),
        CONNECTING("连接设备"),
        DISCOVERING("发现服务"),
        SUBSCRIBING("订阅通知"),
        SENDING_SSID("发送 Wi-Fi 名"),
        SENDING_PASS("发送密码"),
        COMMITTING("提交并连接"),
        WAITING("等待设备联网"),
        SUCCESS("配网成功"),
        FAILED("配网失败")
    }
