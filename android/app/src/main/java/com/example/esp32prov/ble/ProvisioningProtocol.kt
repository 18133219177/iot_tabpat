package com.example.esp32prov.ble

/** Pure wire protocol. A GATT write acknowledgement is distinct from a device event. */
object ProvisioningProtocol {
    sealed interface Event {
        data class Connected(val ip: String) : Event
        data class DeviceId(val id: String) : Event
        data class Error(val reason: String) : Event
        object Connecting : Event
        object Unknown : Event
    }

    fun commands(ssid: String, password: String): List<String> = listOf("S:$ssid", "P:$password", "C")
    fun mask(payload: String): String = if (payload.startsWith("P:")) "P:***" else payload

    fun parse(raw: String): Event {
        val text = raw.trim()
        return when {
            text == "CONNECTED" -> Event.Connected("已联网")
            text.startsWith("CONNECTED ") -> Event.Connected(text.removePrefix("CONNECTED ").trim())
            text == "CONNECTING" -> Event.Connecting
            text.startsWith("ID ") && text.removePrefix("ID ").isNotBlank() ->
                Event.DeviceId(text.removePrefix("ID ").trim())
            text.startsWith("ERR:") -> Event.Error(errorMessage(text.removePrefix("ERR:")))
            else -> Event.Unknown
        }
    }

    private fun errorMessage(code: String): String = when {
        code == "no-ssid" -> "设备未收到 Wi-Fi 名称"
        code == "unknown" -> "设备不认识这条命令，请检查固件协议版本"
        code.startsWith("wifi:") -> "Wi-Fi 连接失败（固件 reason=${code.removePrefix("wifi:")}），请结合固件日志定位"
        else -> "设备返回 $code"
    }
}
