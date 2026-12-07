package com.example.esp32prov.data

import android.content.Context

/** 只持久化非敏感的设备选择与 UI 偏好。 */
class DevicePreferences(context: Context) {
    private val prefs = context.applicationContext.getSharedPreferences("prov", Context.MODE_PRIVATE)

    fun chatArchive(device: String): String = prefs.getString("chat_archive_$device", "") ?: ""
    fun saveChatArchive(device: String, json: String) {
        prefs.edit().putString("chat_archive_$device", json).apply()
    }
    fun preserveUnreadableChat(device: String, raw: String) {
        prefs.edit().putString("chat_recovery_${device}_${System.currentTimeMillis()}", raw).apply()
    }

    /** 已配网过的设备 id 列表（多设备管理起步） */
    val deviceIds: Set<String>
        get() = prefs.getStringSet("device_ids", emptySet()) ?: emptySet()

    fun addDevice(id: String) {
        val cur = deviceIds.toMutableSet()
        cur.add(id)
        prefs.edit().putStringSet("device_ids", cur).apply()
    }

    /** 当前选中/最近配网的设备 */
    var deviceId: String?
        get() = prefs.getString("device_id", null)?.takeIf { it.isNotBlank() }
        set(value) {
            prefs.edit().putString("device_id", value).apply()
            value?.let { addDevice(it) }
        }

    var darkTheme: Boolean
        get() = prefs.getBoolean("dark_theme", true)
        set(value) { prefs.edit().putBoolean("dark_theme", value).apply() }

    var speechTone: String
        get() = prefs.getString("speech_tone", "calm")
            ?.takeIf { it in listOf("calm", "happy", "gentle") } ?: "calm"
        set(value) { prefs.edit().putString("speech_tone", value).apply() }

    fun speechToneFor(device: String): String = prefs.getString("speech_tone_$device", null)
        ?.takeIf { it in listOf("calm", "happy", "gentle") } ?: speechTone

    fun saveSpeechTone(device: String, tone: String) {
        prefs.edit().putString("speech_tone_$device", tone).apply()
    }

    var companionName: String
        get() = prefs.getString("companion_name", "桌边伙伴") ?: "桌边伙伴"
        set(value) { prefs.edit().putString("companion_name", value).apply() }
}
