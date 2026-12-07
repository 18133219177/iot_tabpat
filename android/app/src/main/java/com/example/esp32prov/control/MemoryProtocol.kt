package com.example.esp32prov.control

import org.json.JSONObject

data class MemoryEntry(val id: Long, val text: String, val revision: Int, val updatedAt: Long)
data class MemoryReply(val requestId: String, val ok: Boolean, val detail: String, val items: List<MemoryEntry>, val conflicts: List<MemoryEntry> = emptyList())

object MemoryProtocol {
    fun request(requestId: String, action: String, text: String = "", id: Long = 0, revision: Int = 0): String {
        require(action in listOf("list","save","update","delete","clear"))
        return JSONObject().put("req_id",requestId).put("action","memory_$action")
            .put("text",text).put("memory_id",id).put("revision",revision).toString()
    }
    fun parseResponse(raw: String): MemoryReply? = runCatching {
        val obj=JSONObject(raw)
        if (obj.optString("status") != "memory") return null
        fun entries(arr: org.json.JSONArray): List<MemoryEntry> {
        require(arr.length() <= 100)
        val items=(0 until arr.length()).map { i ->
            val row=arr.getJSONObject(i)
            MemoryEntry(row.getLong("id"),row.getString("text"),row.getInt("revision"),row.getLong("updated_at"))
                .also { require(it.id > 0 && it.revision > 0 && it.text.isNotBlank() && it.text.codePointCount(0, it.text.length) <= 300) }
        }
            return items
        }
        MemoryReply(obj.getString("req_id"),obj.optBoolean("ok"),obj.optString("reply"),
            entries(obj.getJSONArray("memories")),entries(obj.optJSONArray("conflicts") ?: org.json.JSONArray()))
    }.getOrNull()
}
