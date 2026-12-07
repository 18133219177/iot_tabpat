package com.example.esp32prov.control

data class ChatConnectionInfo(val title: String, val detail: String, val canSend: Boolean, val reconnect: Boolean = false)
object ChatConnection {
    fun describe(mqtt: String, gateway: Boolean, device: Boolean, busy: Boolean): ChatConnectionInfo = when {
        mqtt == "CONNECTING" -> ChatConnectionInfo("正在连接", "正在连接消息服务，请稍候。", false)
        mqtt !in listOf("CONNECTED","RECONNECTED") -> ChatConnectionInfo("手机连接已断开", "检查手机网络后点击重新连接，输入内容会保留。", false, true)
        !gateway -> ChatConnectionInfo("电脑网关未连接", "请在电脑上打开 AI-Gateway.cmd，并保持电脑联网。", false, true)
        !device -> ChatConnectionInfo("桌宠离线", "可以继续文字聊天。请检查桌宠电源和 Wi-Fi，暂时无法确认设备操作。", true)
        busy -> ChatConnectionInfo("语音服务繁忙", "正在等待电脑上的语音服务，请稍候。", true)
        else -> ChatConnectionInfo("在你身边", "手机、电脑网关和桌宠已连接。", true)
    }
}
