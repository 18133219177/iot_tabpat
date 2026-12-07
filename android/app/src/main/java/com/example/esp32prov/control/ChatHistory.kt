package com.example.esp32prov.control

import org.json.JSONArray
import org.json.JSONObject

data class ChatSession(val id: String, val title: String = "新对话", val updatedAt: Long = System.currentTimeMillis(), val messages: List<AiChatMessage> = emptyList())
data class ChatBook(val activeId: String = "", val sessions: List<ChatSession> = emptyList())

/** Retire request IDs when their conversation is left; late MQTT events cannot revive it. */
class ChatRequestGate {
    private val retired = linkedSetOf<String>()
    fun retire(messages: List<AiChatMessage>) {
        messages.filter { !it.fromUser }.forEach { retired.add(it.id) }
    }
    fun accepts(id: String, status: String, exists: Boolean): Boolean =
        id !in retired && (exists || status == "user_voice")
}

object ChatHistory {
    fun restore(messages: List<AiChatMessage>): List<AiChatMessage> = messages.map { msg ->
        if (msg.fromUser) msg else msg.copy(
            pending=false,
            isError=msg.isError || msg.pending,
            text=if (msg.pending) "${msg.text}\n\n回复已中断，可重新发送。" else msg.text,
            speechStatus=if (msg.speechStatus in listOf("","queued","synthesizing","sending","playing") || msg.pending) "cancelled" else msg.speechStatus,
            speechDetail=if (msg.pending || msg.speechStatus in listOf("","queued","synthesizing","sending","playing")) "历史消息，不自动播报" else msg.speechDetail)
    }

    fun context(messages: List<AiChatMessage>): List<Pair<String, String>> = messages
        .filter { !it.fromUser && !it.pending && !it.isError && it.text.isNotBlank() }
        .mapNotNull { answer -> messages.firstOrNull { it.id == "${answer.id}-u" && it.fromUser }
            ?.let { user -> listOf("user" to user.text.removePrefix("🎤 ").take(2000), "assistant" to answer.text.take(4000)) } }
        .takeLast(10).flatten()

    fun encode(book: ChatBook): String = JSONObject().put("active",book.activeId).put("sessions",JSONArray().apply {
        book.sessions.forEach { session -> put(JSONObject().put("id",session.id).put("title",session.title).put("updated",session.updatedAt)
            .put("messages",JSONArray().apply { session.messages.forEach { msg -> put(JSONObject()
                .put("id",msg.id).put("user",msg.fromUser).put("text",msg.text).put("pending",msg.pending).put("error",msg.isError)
                .put("actions",JSONArray(msg.actions)).put("model",msg.model).put("speech",msg.speechStatus)
                .put("detail",msg.speechDetail).put("request",msg.requestText)) } })) }
    }).toString()

    fun decode(raw: String): ChatBook {
        if (raw.isBlank()) return ChatBook()
        val root=JSONObject(raw)
        val sessions=root.getJSONArray("sessions")
        return ChatBook(root.optString("active"), (0 until sessions.length()).map { i ->
            val s=sessions.getJSONObject(i);val msgs=s.getJSONArray("messages")
            ChatSession(s.getString("id"),s.optString("title","新对话"),s.optLong("updated"), (0 until msgs.length()).map { j ->
                val m=msgs.getJSONObject(j);val actions=m.optJSONArray("actions") ?: JSONArray()
                AiChatMessage(m.getString("id"),m.getBoolean("user"),m.getString("text"),
                    (0 until actions.length()).map { actions.getString(it) },m.optBoolean("pending"),m.optBoolean("error"),
                    m.optString("model"),m.optString("speech"),m.optString("detail"),m.optString("request"))
            })
        })
    }
}
