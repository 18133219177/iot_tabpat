package com.example.esp32prov.control

import android.app.Application
import android.os.SystemClock
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import androidx.compose.runtime.*
import com.example.esp32prov.data.DevicePreferences
import com.example.esp32prov.mqtt.MqttManager
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import org.json.JSONObject

class DeviceControlViewModel(application: Application) : AndroidViewModel(application) {
    companion object {
        // 测试用固件下载地址；正式产品应从后端接口拉取最新版本信息
        const val OTA_FIRMWARE_URL = "http://10.221.238.8:8000/ble-prov.bin"
        const val OTA_SIG_URL = "http://10.221.238.8:8000/ble-prov.sig"
        // 设备离线判定阈值（毫秒）：LWT(online=false) 或超过此时长无上报都算离线
        const val OFFLINE_AFTER_MS = 10_000L
    }

    private val preferences = DevicePreferences(application)
    val memories = mutableStateListOf<MemoryEntry>()
    val memoryConflicts = mutableStateListOf<MemoryEntry>()
    var memoryStatus by mutableStateOf("连接电脑后查看长期记忆")
        private set
    var memoryBusy by mutableStateOf(false)
        private set
    private var memoryRequestId = ""
    private var memoryTimeout: Job? = null
    private var memoryRefreshPending = false

    fun refreshMemories() = requestMemory("list")
    fun saveMemory(text: String) = requestMemory("save", text)
    fun updateMemory(id: Long, revision: Int, text: String) = requestMemory("update", text, id, revision)
    fun deleteMemory(id: Long, revision: Int) = requestMemory("delete", id = id, revision = revision)
    fun clearMemories() = requestMemory("clear")

    private fun requestMemory(action: String, text: String = "", id: Long = 0, revision: Int = 0) {
        if (memoryBusy) return
        if (!chatConnection.canSend) {
            memoryStatus = "连接电脑网关后可查看和管理长期记忆"
            return
        }
        if (action in listOf("save","update") && (text.trim().isEmpty() || text.codePointCount(0, text.length) > 300)) {
            memoryStatus = "每条记忆需为 1 到 300 字"
            return
        }
        memoryRequestId = "memory-${java.util.UUID.randomUUID()}"
        val request = memoryRequestId
        memoryBusy = true
        memoryConflicts.clear()
        memoryStatus = if (action == "list") "正在读取长期记忆…" else "正在等待网关确认…"
        mqtt.sendAiRequest(MemoryProtocol.request(request, action, text.trim(), id, revision))
        memoryTimeout?.cancel()
        memoryTimeout = viewModelScope.launch {
            delay(10_000)
            if (memoryRequestId == request) {
                memoryRequestId = ""
                memoryBusy = false
                memoryStatus = "未收到确认，请刷新列表核对后重试"
            }
        }
    }

    private fun handleMemoryResponse(response: MemoryReply) {
        if (response.requestId != memoryRequestId) return
        memoryTimeout?.cancel()
        memoryRequestId = ""
        memories.clear(); memories.addAll(response.items)
        memoryConflicts.clear(); memoryConflicts.addAll(response.conflicts)
        memoryBusy = false
        memoryStatus = response.detail.ifBlank { if (response.ok) "已同步长期记忆" else "操作未确认，请刷新后核对" }
        if (memoryRefreshPending) {
            memoryRefreshPending = false
            refreshMemories()
        }
    }
    var speechTone by mutableStateOf(preferences.speechTone)
        private set
    var voiceSyncStatus by mutableStateOf("待连接后同步")
        private set
    var companionName by mutableStateOf(preferences.companionName)
        private set
    private var voiceSettingRequest = ""
    private var voiceSyncJob: Job? = null

    fun renameCompanion(name: String) {
        companionName = name.trim().take(12).ifBlank { "桌边伙伴" }
        preferences.companionName = companionName
    }

    fun syncVoiceSetting() {
        voiceSyncJob?.cancel()
        voiceSyncStatus = "已保存，待连接后同步"
        if (!mqttConnected || !aiGatewayStatus.online) return
        voiceSettingRequest = "voice-setting-${java.util.UUID.randomUUID()}"
        val request = voiceSettingRequest
        voiceSyncStatus = "正在同步到桌宠…"
        mqtt.sendAiRequest(AiProtocol.encodeVoiceSetting(request, speechTone))
        voiceSyncJob = viewModelScope.launch {
            delay(8_000)
            if (voiceSettingRequest == request) voiceSyncStatus = "同步未确认，点击重试"
        }
    }

    fun selectSpeechTone(tone: String) {
        if (tone !in listOf("calm", "happy", "gentle")) return
        speechTone = tone
        controlId?.let { preferences.saveSpeechTone(it, tone) }
        syncVoiceSetting()
    }
    var controlId by mutableStateOf<String?>(null)
        private set
    var darkTheme by mutableStateOf(preferences.darkTheme)
        private set
    var mqttConnected by mutableStateOf(false)
        private set
    var deviceState by mutableStateOf(DeviceState())
        private set
    var lastStateAt by mutableStateOf(0L)
        private set
    private val pending = PendingCommands()
    /** 数据看板：内存中保留最近的上报快照（最近 60 条 ≈ 2 分钟） */
    val stateHistory = mutableStateListOf<DeviceState>()
    /** AI 对话伴侣状态与聊天记录 */
    var aiGatewayStatus by mutableStateOf(AiGatewayStatus())
        private set
    var aiThinking by mutableStateOf(false)
        private set
    val aiMessages = mutableStateListOf<AiChatMessage>()
    val chatSessions = mutableStateListOf<ChatSession>()
    var activeChatId by mutableStateOf("")
        private set
    var historyNotice by mutableStateOf("")
        private set
    private var mqttStatus by mutableStateOf("DISCONNECTED")
    private var connectionNow by mutableStateOf(System.currentTimeMillis())
    private var connectionTicker: Job? = null
    private val chatRequests = ChatRequestGate()
    val chatConnection: ChatConnectionInfo
        get() = ChatConnection.describe(mqttStatus, aiGatewayStatus.online,
            deviceState.online && connectionNow - lastStateAt < OFFLINE_AFTER_MS,
            (micRecognition?.status == "waiting" && micRecognition?.detail?.contains("繁忙") == true) ||
                aiMessages.lastOrNull()?.let { it.speechStatus == "synthesizing" && it.speechDetail.contains("繁忙") } == true)

    private fun saveChat() {
        val device = controlId ?: return
        if (activeChatId.isBlank()) return
        val index = chatSessions.indexOfFirst { it.id == activeChatId }
        val title = aiMessages.firstOrNull { it.fromUser }?.text?.take(24) ?: "新对话"
        val snapshot = ChatSession(activeChatId, title, System.currentTimeMillis(), aiMessages.toList())
        if (index >= 0) chatSessions[index] = snapshot else chatSessions.add(snapshot)
        preferences.saveChatArchive(device, ChatHistory.encode(ChatBook(activeChatId, chatSessions.toList())))
    }

    private fun endChatWork() {
        stopAiSpeech()
        chatRequests.retire(aiMessages)
        aiTimeoutJobs.values.forEach { it.cancel() }
        aiTimeoutJobs.clear()
        val restored = ChatHistory.restore(aiMessages.toList())
        aiMessages.clear(); aiMessages.addAll(restored)
        aiThinking = false
    }

    fun newChat() {
        endChatWork(); saveChat()
        activeChatId = java.util.UUID.randomUUID().toString()
        aiMessages.clear(); saveChat()
    }

    fun selectChat(id: String) {
        if (id == activeChatId || chatSessions.none { it.id == id }) return
        endChatWork(); saveChat()
        val session = chatSessions.first { it.id == id }
        activeChatId = id
        aiMessages.clear(); aiMessages.addAll(ChatHistory.restore(session.messages))
        saveChat()
    }

    fun deleteChat(id: String) {
        chatSessions.firstOrNull { it.id == id }?.let { chatRequests.retire(it.messages) }
        if (id == activeChatId) newChat()
        chatSessions.removeAll { it.id == id }
        saveChat()
    }

    fun retryAiMessage(id: String) {
        val message = aiMessages.firstOrNull { it.id == id && it.isError && !it.fromUser } ?: return
        if (message.requestText.isNotBlank()) sendAiMessage(message.requestText)
    }

    fun reconnectChat() {
        val id = controlId ?: return
        aiGatewayStatus = AiGatewayStatus()
        lastStateAt = 0
        mqtt.connect(id)
    }
    var micRecognition by mutableStateOf<MicRecognitionState?>(null)
        private set
    private var micRetryTimeout: Job? = null

    fun retryMicRecognition() {
        val state = micRecognition ?: return
        if (!state.retryable) return
        if (!chatConnection.canSend) {
            micRecognition = state.copy(detail = "连接恢复后可重试识别")
            return
        }
        val transferId = state.reqId.removePrefix("voice-").toLongOrNull() ?: return
        mqtt.sendAiRequest(AiProtocol.encodeMicRetry("mic-retry-${java.util.UUID.randomUUID()}", transferId))
        micRecognition = state.copy(status = "waiting", detail = "正在重试识别…", retryable = false)
        micRetryTimeout?.cancel()
        micRetryTimeout = viewModelScope.launch {
            delay(10_000)
            if (micRecognition?.reqId == state.reqId && micRecognition?.sequence == state.sequence)
                micRecognition = state.copy(detail = "暂未收到确认，请检查连接后重试")
        }
    }
    private val aiTimeoutJobs = mutableMapOf<String, Job>()
    private fun canCancel(message: AiChatMessage): Boolean = !message.fromUser &&
        (message.speechStatus in setOf("queued", "synthesizing", "sending", "playing") ||
            (!message.isError && message.speechStatus.isBlank()))
    val canStopSpeech: Boolean
        get() = aiMessages.any(::canCancel)

    fun stopAiSpeech() {
        aiMessages.filter(::canCancel).forEach { msg ->
            mqtt.sendAiRequest(AiProtocol.encodeStopSpeech(msg.id))
            val idx = aiMessages.indexOfFirst { it.id == msg.id }
            if (idx >= 0) aiMessages[idx] = aiMessages[idx].copy(speechDetail = "正在停止播报…")
        }
    }
    private var revision by mutableStateOf(0)
    private var expiry: Job? = null
    private var lastVersion = 0L

    val shownPower: Boolean
        get() {
            revision; return pending.power ?: deviceState.power
        }
    val shownMode: Int
        get() {
            revision; return pending.mode ?: deviceState.mode
        }
    val shownBrightness: Int
        get() {
            revision; return pending.brightness ?: deviceState.brightness
        }
    val shownVolume: Int
        get() {
            revision; return pending.volume ?: deviceState.volume
        }
    val shownPage: Int
        get() {
            revision; return pending.page ?: deviceState.page
        }
    val shownFace: Int
        get() {
            revision; return pending.face ?: deviceState.face
        }
    val syncing: Boolean
        get() {
            revision; return pending.active
        }

    private val mqtt = MqttManager(
        onPayload = { payload ->
            DeviceStateParser.parse(payload, deviceState)?.let { state ->
                deviceState = state
                lastStateAt = System.currentTimeMillis()
                if (state.online) pending.acknowledge(state.version)
                stateHistory.add(state)
                if (stateHistory.size > 60) stateHistory.removeAt(0)
                revision++
            }
        },
        onStatus = { status ->
            mqttStatus = status.name
            mqttConnected =
                status == MqttManager.Status.CONNECTED || status == MqttManager.Status.RECONNECTED
            if (mqttConnected) { syncVoiceSetting(); refreshMemories() }
            else {
                memoryTimeout?.cancel()
                memoryRequestId = ""
                memoryBusy = false
                memoryStatus = "连接已断开，恢复后请刷新核对记忆"
                voiceSyncJob?.cancel()
                voiceSyncStatus = "已保存，待连接后同步"
            }
        },
        onAiResponse = { payload ->
            val memoryReply = MemoryProtocol.parseResponse(payload)
            if (memoryReply != null) handleMemoryResponse(memoryReply)
            else AiProtocol.parseResponse(payload)?.let(::handleAiResponse)
        },
        onAiStatus = { payload ->
            AiProtocol.parseGatewayStatus(payload)?.let {
                micRecognition = null
                micRetryTimeout?.cancel()
                aiGatewayStatus = it
                syncVoiceSetting()
                refreshMemories()
            }
        }
    )

    init {
        // 不再启动即连接：应用启动先落到首页（设备列表），由用户点选设备后再进概览
    }

    fun open(id: String) {
        close()
        controlId = id
        speechTone = preferences.speechToneFor(id)
        deviceState = DeviceState()
        historyNotice = ""
        val raw = preferences.chatArchive(id)
        val book = runCatching { ChatHistory.decode(raw) }.getOrElse {
            preferences.preserveUnreadableChat(id, raw)
            historyNotice = "历史记录读取失败，原始数据已保留；新消息会另行保存。"
            ChatBook()
        }
        chatSessions.addAll(book.sessions.map { it.copy(messages = ChatHistory.restore(it.messages)) })
        chatSessions.forEach { chatRequests.retire(it.messages) }
        activeChatId = book.activeId.takeIf { selected -> chatSessions.any { it.id == selected } }
            ?: chatSessions.firstOrNull()?.id ?: java.util.UUID.randomUUID().toString()
        aiMessages.addAll(chatSessions.firstOrNull { it.id == activeChatId }?.messages.orEmpty())
        connectionNow = System.currentTimeMillis()
        connectionTicker = viewModelScope.launch {
            while (controlId == id) { delay(1_000); connectionNow = System.currentTimeMillis() }
        }
        mqtt.connect(id)
    }

    fun sendMode(command: String) {
        val mode = if (command.startsWith("#")) 4 else command.toIntOrNull() ?: return
        val rgb = if (command.startsWith("#")) command.removePrefix("#").uppercase() else null
        val version = nextVersion()
        pending.setMode(mode, rgb, version, SystemClock.elapsedRealtime())
        refreshExpiry()
        publishDesired(version)
    }

    fun sendBrightness(percent: Int) {
        val version = nextVersion()
        pending.setBrightness(percent, version, SystemClock.elapsedRealtime())
        refreshExpiry()
        publishDesired(version)
    }

    fun sendVolume(percent: Int) {
        val version = nextVersion()
        pending.setVolume(percent.coerceIn(0, 100), version, SystemClock.elapsedRealtime())
        refreshExpiry()
        publishDesired(version)
    }

    fun sendPower(on: Boolean) {
        val version = nextVersion()
        pending.setPower(on, version, SystemClock.elapsedRealtime())
        refreshExpiry()
        publishDesired(version)
    }

    fun sendPage(page: Int) {
        val version = nextVersion()
        pending.setPage(page.coerceIn(0, 1), version, SystemClock.elapsedRealtime())
        refreshExpiry()
        publishDesired(version)
    }

    fun sendFace(face: Int) {
        val version = nextVersion()
        pending.setFace(face.coerceIn(-1, 20), version, SystemClock.elapsedRealtime())
        refreshExpiry()
        publishDesired(version)
    }

    fun sendPoke(kind: String) {
        mqtt.sendCommand("K:$kind")
    }

    fun sendAiMessage(rawText: String) {
        val text = rawText.trim().take(2000)
        if (text.isEmpty() || !chatConnection.canSend) return
        val context = ChatHistory.context(aiMessages)
        stopAiSpeech()
        val reqId = "req-${java.util.UUID.randomUUID()}"
        aiMessages.add(AiChatMessage(id = "$reqId-u", fromUser = true, text = text))
        aiMessages.add(AiChatMessage(id = reqId, fromUser = false, text = "正在思考并联动桌宠…", pending = true, requestText = text))
        aiThinking = true
        saveChat()
        mqtt.sendAiRequest(AiProtocol.encodeRequest(reqId, text, speechTone, context))

        refreshAiTimeout(reqId)
    }

    private fun refreshAiTimeout(reqId: String) {
        aiTimeoutJobs.remove(reqId)?.cancel()
        aiTimeoutJobs[reqId] = viewModelScope.launch {
            delay(45_000)
            val idx = aiMessages.indexOfLast { it.id == reqId && it.pending }
            if (idx >= 0) {
                aiMessages[idx] = aiMessages[idx].copy(
                    text = "暂未收到回复。请检查连接状态后重试；如果刚才包含设备操作，请先确认是否已经执行。",
                    pending = false,
                    isError = true
                )
                aiThinking = aiMessages.any { it.pending }
                saveChat()
            }
            aiTimeoutJobs.remove(reqId)
        }
    }

    private fun handleAiResponse(res: AiResponse) {
        if (res.status == "memory_changed") {
            if (memoryBusy) memoryRefreshPending = true else refreshMemories()
            return
        }
        if (res.status == "mic") {
            val next = AiProtocol.applyMic(micRecognition, res)
            if (next != micRecognition) {
                micRetryTimeout?.cancel()
                micRecognition = next
            }
            return
        }
        if (res.status == "voice_settings") {
            if (res.reqId == voiceSettingRequest) {
                voiceSyncJob?.cancel()
                voiceSyncStatus = if (res.settingsOk && res.speechTone == speechTone)
                    "已同步 · App 与桌宠麦克风共用" else "同步失败，点击重试"
            }
            return
        }
        val idx = aiMessages.indexOfLast { it.id == res.reqId }
        // A late response must never recreate a cleared, deleted or switched chat.
        if (!chatRequests.accepts(res.reqId, res.status, idx >= 0)) return
        when (res.status) {
            "partial" -> {
                if (idx >= 0 && aiMessages[idx].pending) {
                    aiMessages[idx] = aiMessages[idx].copy(text = res.reply, model = res.model)
                    refreshAiTimeout(res.reqId)
                }
            }
            "user_voice" -> {
                val userMsgId = "${res.reqId}-u"
                if (aiMessages.none { it.id == userMsgId } && res.reply.isNotBlank()) {
                    aiMessages.add(AiChatMessage(id = userMsgId, fromUser = true, text = "🎤 ${res.reply}"))
                }
                if (idx < 0) {
                    aiMessages.add(AiChatMessage(id = res.reqId, fromUser = false, text = "桌宠思考中…", pending = true, requestText = res.reply))
                    aiThinking = true
                    refreshAiTimeout(res.reqId)
                }
            }
            "speech" -> {
                if (idx >= 0) aiMessages[idx] = AiProtocol.applySpeech(aiMessages[idx], res)
            }
            "thinking" -> {
                if (idx >= 0) {
                    aiMessages[idx] = aiMessages[idx].copy(
                        text = "思考中（${res.model.ifBlank { "AI" }}）…",
                        pending = true,
                        model = res.model
                    )
                }
            }
            "done", "error" -> {
                aiTimeoutJobs.remove(res.reqId)?.cancel()
                val msg = AiProtocol.applyReply(aiMessages.getOrNull(idx), res)
                if (idx >= 0) aiMessages[idx] = msg else aiMessages.add(msg)
                aiThinking = aiMessages.any { it.pending }
            }
        }
        if (res.status != "partial") saveChat()
    }

    fun clearAiChat() {
        stopAiSpeech()
        chatRequests.retire(aiMessages)
        aiTimeoutJobs.values.forEach { it.cancel() }
        aiTimeoutJobs.clear()
        aiMessages.clear()
        aiThinking = false
        saveChat()
    }

    /** version 用毫秒时间戳，且保证严格递增（同毫秒连续操作也不重号） */
    private fun nextVersion(): Long {
        val now = System.currentTimeMillis()
        lastVersion = if (now > lastVersion) now else lastVersion + 1
        return lastVersion
    }

    /** 下发合并后的完整期望状态（pending 优先于设备上报），实现字段级合并 */
    private fun publishDesired(version: Long) {
        val json = JSONObject().apply {
            put("version", version)
            put("power", pending.power ?: deviceState.power)
            put("mode", pending.mode ?: deviceState.mode)
            put("bright", pending.brightness ?: deviceState.brightness)
            put("vol", pending.volume ?: deviceState.volume)
            put("rgb", pending.rgb ?: deviceState.rgb)
            put("page", pending.page ?: deviceState.page)
            put("face", pending.face ?: deviceState.face)
        }.toString()
        mqtt.sendDesired(json)
    }

    fun sendOta(url: String, sig: String) {
        mqtt.sendOta(url, sig)
    }

    /** 设备离线判定：收到 LWT(online=false) 或 10 秒无上报都算离线 */
    private fun isDeviceOffline() =
        !deviceState.online || System.currentTimeMillis() - lastStateAt > OFFLINE_AFTER_MS

    private fun refreshExpiry() {
        revision++
        expiry?.cancel()
        expiry = viewModelScope.launch {
            var wasOffline = isDeviceOffline()
            while (pending.active) {
                delay(100)
                val offline = isDeviceOffline()
                if (!offline) {
                    // 设备刚从离线恢复时重新计时，等它确认，别让 pending 立刻过期
                    if (wasOffline) pending.refreshDeadlines(SystemClock.elapsedRealtime())
                    pending.expire(SystemClock.elapsedRealtime())
                }
                wasOffline = offline
                revision++
            }
        }
    }

    fun toggleTheme() {
        darkTheme = !darkTheme
        preferences.darkTheme = darkTheme
    }

    fun close() {
        memoryTimeout?.cancel()
        memoryRequestId = ""
        memoryRefreshPending = false
        memoryBusy = false
        memoryConflicts.clear()
        memories.clear()
        memoryStatus = "连接电脑后查看长期记忆"
        endChatWork()
        saveChat()
        connectionTicker?.cancel()
        micRecognition = null
        micRetryTimeout?.cancel()
        voiceSyncJob?.cancel()
        voiceSettingRequest = ""
        voiceSyncStatus = "待连接后同步"
        expiry?.cancel()
        aiTimeoutJobs.values.forEach { it.cancel() }
        aiTimeoutJobs.clear()
        pending.clear()
        stateHistory.clear()
        aiMessages.clear()
        chatSessions.clear()
        activeChatId = ""
        aiThinking = false
        aiGatewayStatus = AiGatewayStatus()
        revision++
        mqtt.disconnect()
        controlId = null
        mqttConnected = false
        mqttStatus = "DISCONNECTED"
        lastStateAt = 0
    }

    override fun onCleared() {
        memoryTimeout?.cancel()
        endChatWork()
        saveChat()
        connectionTicker?.cancel()
        micRetryTimeout?.cancel()
        voiceSyncJob?.cancel()
        expiry?.cancel()
        aiTimeoutJobs.values.forEach { it.cancel() }
        aiTimeoutJobs.clear()
        mqtt.close()
    }
}
