package com.example.esp32prov.control

import org.json.JSONObject

data class AiChatMessage(
    val id: String,
    val fromUser: Boolean,
    val text: String,
    val actions: List<String> = emptyList(),
    val pending: Boolean = false,
    val isError: Boolean = false,
    val model: String = "",
    val speechStatus: String = "",
    val speechDetail: String = "",
    val requestText: String = ""
)

data class AiGatewayStatus(
    val online: Boolean = false,
    val mode: String = "",
    val model: String = ""
)

data class AiResponse(
    val reqId: String,
    val status: String,
    val reply: String,
    val actions: List<String>,
    val model: String,
    val speechStatus: String = "",
    val speechDetail: String = "",
    val speechTone: String = "",
    val settingsOk: Boolean = false,
    val micStatus: String = "",
    val micRetryable: Boolean = false,
    val micSequence: Long = 0
)

data class MicRecognitionState(val reqId: String, val status: String, val detail: String,
    val retryable: Boolean, val sequence: Long)

object AiProtocol {
    fun applyMic(current: MicRecognitionState?, response: AiResponse): MicRecognitionState? {
        if (response.status != "mic") return current
        if (current != null) {
            if (response.micSequence <= current.sequence) return current
            if (response.reqId != current.reqId && response.micStatus != "receiving") return current
        }
        return MicRecognitionState(response.reqId, response.micStatus, response.reply, response.micRetryable, response.micSequence)
    }
    fun applySpeech(message: AiChatMessage, response: AiResponse): AiChatMessage {
        val phases = listOf("", "queued", "synthesizing", "sending", "playing")
        val terminal = setOf("done", "error", "skipped", "cancelled")
        if (message.id != response.reqId || response.status != "speech" || message.speechStatus in terminal)
            return message
        if (response.speechStatus !in terminal &&
            (response.speechStatus !in phases || phases.indexOf(response.speechStatus) < phases.indexOf(message.speechStatus)))
            return message
        return message.copy(speechStatus = response.speechStatus, speechDetail = response.speechDetail)
    }

    fun applyReply(previous: AiChatMessage?, response: AiResponse): AiChatMessage =
        (previous?.takeIf { it.id == response.reqId } ?: AiChatMessage(response.reqId, false, "")).copy(
            text = response.reply.ifBlank { "已执行完毕！" }, actions = response.actions,
            pending = false, isError = response.status == "error", model = response.model
        )

    fun encodeRequest(reqId: String, text: String, speechTone: String = "calm", context: List<Pair<String, String>>? = null): String =
        JSONObject()
            .put("req_id", reqId)
            .put("text", text)
            .put("speech_tone", speechTone.takeIf { it in listOf("calm", "happy", "gentle") } ?: "calm")
            .apply { if (context != null) put("context", org.json.JSONArray().apply {
                context.forEach { (role, content) -> put(JSONObject().put("role", role).put("content", content)) }
            }) }
            .toString()

    fun encodeStopSpeech(reqId: String): String = JSONObject()
        .put("req_id", reqId).put("action", "stop_speech").toString()

    fun encodeVoiceSetting(reqId: String, tone: String): String = JSONObject()
        .put("req_id", reqId).put("action", "set_voice_style").put("speech_tone", tone).toString()

    fun encodeMicRetry(requestId: String, transferId: Long): String = JSONObject()
        .put("req_id", requestId).put("action", "retry_mic").put("transfer_id", transferId).toString()

    fun parseResponse(payload: String): AiResponse? = runCatching {
        val json = JSONObject(payload)
        val reqId = json.optString("req_id").takeIf { it.isNotBlank() } ?: return null
        val status = json.optString("status", "done")
        val reply = json.optString("reply", "")
        val model = json.optString("model", "")
        val arr = json.optJSONArray("actions")
        val actions = buildList {
            if (arr != null) {
                for (i in 0 until arr.length()) {
                    arr.optString(i).takeIf { it.isNotBlank() }?.let(::add)
                }
            }
        }
        AiResponse(reqId = reqId, status = status, reply = reply, actions = actions, model = model,
            speechStatus = json.optString("speech_status", ""),
            speechDetail = json.optString("speech_detail", ""),
            speechTone = json.optString("speech_tone", ""), settingsOk = json.optBoolean("ok", false),
            micStatus = json.optString("mic_status", ""), micRetryable = json.optBoolean("retryable", false),
            micSequence = json.optLong("mic_seq", 0))
    }.getOrNull()

    fun parseGatewayStatus(payload: String): AiGatewayStatus? = runCatching {
        val json = JSONObject(payload)
        AiGatewayStatus(
            online = json.optBoolean("online", false),
            mode = json.optString("mode", ""),
            model = json.optString("model", "")
        )
    }.getOrNull()
}
