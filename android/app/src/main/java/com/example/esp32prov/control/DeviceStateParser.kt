package com.example.esp32prov.control

import org.json.JSONObject

data class DeviceState(
    val online: Boolean = false,
    val power: Boolean = true,
    val mode: Int = 0,
    val brightness: Int = 48,
    val volume: Int = 35,
    val rgb: String = "FF3B30",
    val page: Int = 0,
    val face: Int = -1,
    val activeFace: Int = 0,
    val rssi: Int = 0,
    val firmware: String = "",
    val otaProgress: Int = -1,
    val version: Long = 0,
    val time: Long = 0,
    val temp: Float = 0f,
    val humidity: Float = 0f,
    val tvoc: Int = 0,
    val eco2: Int = 0,
    val aqi: Int = 0
)

/** Decodes device telemetry; missing optional fields preserve the last known values. */
object DeviceStateParser {
    fun parse(payload: String, previous: DeviceState): DeviceState? = runCatching {
        val json = JSONObject(payload)
        val online = json.optBoolean("online", false)
        if (!online) previous.copy(online = false) else previous.copy(
            online = true,
            power = json.optBoolean("power", previous.power),
            mode = json.optInt("mode", previous.mode).takeIf { it in 0..5 } ?: previous.mode,
            brightness = json.optInt("bright", previous.brightness).coerceIn(5, 100),
            volume = json.optInt("vol", previous.volume).coerceIn(0, 100),
            rgb = json.optString("rgb").takeIf { it.matches(Regex("[0-9a-fA-F]{6}")) }?.uppercase() ?: previous.rgb,
            page = json.optInt("page", previous.page).takeIf { it in 0..1 } ?: previous.page,
            face = json.optInt("face", previous.face).takeIf { it in -1..20 } ?: previous.face,
            activeFace = json.optInt("active_face", previous.activeFace).takeIf { it in 0..20 } ?: previous.activeFace,
            rssi = json.optInt("rssi", previous.rssi),
            firmware = json.optString("firmware", previous.firmware),
            otaProgress = json.optInt("ota", -1),
            version = json.optLong("version", previous.version),
            time = json.optLong("time", previous.time),
            temp = json.optDouble("temp", previous.temp.toDouble()).toFloat(),
            humidity = json.optDouble("humidity", previous.humidity.toDouble()).toFloat(),
            tvoc = json.optInt("tvoc", previous.tvoc),
            eco2 = json.optInt("eco2", previous.eco2),
            aqi = json.optInt("aqi", previous.aqi)
        )
    }.getOrNull()
}
