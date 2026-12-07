package com.example.esp32prov.ui

import android.app.Activity
import android.content.ActivityNotFoundException
import android.content.Intent
import android.speech.RecognizerIntent
import android.widget.Toast
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.interaction.collectIsDraggedAsState
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.platform.LocalClipboardManager
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.example.esp32prov.control.AiChatMessage
import com.example.esp32prov.control.ChatSession
import com.example.esp32prov.control.ChatConnectionInfo
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import com.example.esp32prov.control.DeviceState
import com.example.esp32prov.control.MicRecognitionState
import com.example.esp32prov.control.MemoryEntry

@OptIn(ExperimentalMaterial3Api::class, ExperimentalLayoutApi::class)
@Composable
fun AiChatScreen(
    deviceState: DeviceState,
    messages: List<AiChatMessage>,
    sessions: List<ChatSession>,
    activeSessionId: String,
    onNewSession: () -> Unit,
    onSelectSession: (String) -> Unit,
    onDeleteSession: (String) -> Unit,
    onRetryMessage: (String) -> Unit,
    connection: ChatConnectionInfo,
    onReconnect: () -> Unit,
    historyNotice: String,
    speechTone: String,
    onSpeechToneChange: (String) -> Unit,
    companionName: String,
    onRename: (String) -> Unit,
    voiceSyncStatus: String,
    onRetrySync: () -> Unit,
    memories: List<MemoryEntry>,
    memoryStatus: String,
    memoryConflicts: List<MemoryEntry>,
    memoryBusy: Boolean,
    onRefreshMemories: () -> Unit,
    onSaveMemory: (String) -> Unit,
    onUpdateMemory: (Long, Int, String) -> Unit,
    onDeleteMemory: (Long, Int) -> Unit,
    onClearMemories: () -> Unit,
    micRecognition: MicRecognitionState?,
    onRetryMic: () -> Unit,
    canStopSpeech: Boolean,
    onStopSpeech: () -> Unit,
    thinking: Boolean,
    dark: Boolean,
    onToggleTheme: () -> Unit,
    onSend: (String) -> Unit,
    onClear: () -> Unit,
    onBack: () -> Unit
) {
    val bg = if (dark) Color(0xFF171819) else Color(0xFFFAFAF8)
    val fg = if (dark) Color(0xFFE9E9E5) else Color(0xFF242623)
    val muted = if (dark) Color(0xFF9A9D98) else Color(0xFF73776F)
    val soft = if (dark) Color(0xFF27292A) else Color(0xFFEEEFEA)
    val line = if (dark) Color(0xFF363936) else Color(0xFFE1E3DD)
    val accent = if (dark) Color(0xFFA9C5B2) else Color(0xFF496454)
    val scheme = if (dark) darkColorScheme(primary = fg, onPrimary = bg, surface = bg, onSurface = fg,
        background = bg, onBackground = fg, surfaceVariant = soft, onSurfaceVariant = muted, outline = line)
    else lightColorScheme(primary = fg, onPrimary = bg, surface = bg, onSurface = fg,
        background = bg, onBackground = fg, surfaceVariant = soft, onSurfaceVariant = muted, outline = line)
    val context = LocalContext.current
    val clipboard = LocalClipboardManager.current
    var input by rememberSaveable(activeSessionId) { mutableStateOf("") }
    var showHistory by rememberSaveable { mutableStateOf(false) }
    var showConnection by remember { mutableStateOf(false) }
    var deleteSession by remember { mutableStateOf<ChatSession?>(null) }
    var retryMessageId by remember(activeSessionId) { mutableStateOf<String?>(null) }
    val dateFormat = remember { SimpleDateFormat("MM月dd日 HH:mm", Locale.CHINA) }
    var showSettings by rememberSaveable { mutableStateOf(false) }
    var showMemories by rememberSaveable { mutableStateOf(false) }
    var confirmClear by remember { mutableStateOf(false) }
    var nameDraft by remember(companionName) { mutableStateOf(companionName) }
    val listState = rememberLazyListState()
    val dragging by listState.interactionSource.collectIsDraggedAsState()
    var followLatest by remember { mutableStateOf(true) }
    LaunchedEffect(activeSessionId) {
        followLatest = true
        confirmClear = false
        if (messages.isNotEmpty()) listState.scrollToItem(messages.lastIndex, Int.MAX_VALUE)
    }
    LaunchedEffect(listState) {
        var userScroll = false
        snapshotFlow { dragging to listState.isScrollInProgress }.collect { (dragged, scrolling) ->
            if (dragged) {
                userScroll = true
                followLatest = false
            } else if (userScroll && !scrolling) {
                followLatest = !listState.canScrollForward
                userScroll = false
            }
        }
    }
    LaunchedEffect(messages.size, messages.lastOrNull()?.text, messages.lastOrNull()?.speechStatus) {
        if (messages.isNotEmpty() && followLatest && !listState.isScrollInProgress) {
            listState.scrollToItem(messages.lastIndex, Int.MAX_VALUE)
        }
    }
    fun send(text: String) {
        if (text.isBlank() || !connection.canSend) return
        followLatest = true
        onSend(text.trim().take(2000))
    }
    fun submit() {
        if (input.isBlank() || !connection.canSend) return
        send(input)
        input = ""
    }
    val voiceLauncher = rememberLauncherForActivityResult(ActivityResultContracts.StartActivityForResult()) { result ->
        if (result.resultCode == Activity.RESULT_OK) {
            result.data?.getStringArrayListExtra(RecognizerIntent.EXTRA_RESULTS)?.firstOrNull()
                ?.takeIf { it.isNotBlank() }?.let { input = it.take(2000) }
        }
    }

    MaterialTheme(colorScheme = scheme) {
        Column(Modifier.fillMaxSize().background(bg).imePadding()) {
            Row(Modifier.fillMaxWidth().padding(horizontal = 8.dp, vertical = 6.dp),
                verticalAlignment = Alignment.CenterVertically) {
                IconButton(onClick = onBack, modifier = Modifier.semantics { contentDescription = "返回设备" }) {
                    ChatGlyph("back", fg)
                }
                Column(Modifier.weight(1f).padding(start = 4.dp)) {
                    Text(companionName, fontSize = 17.sp, fontWeight = FontWeight.SemiBold, color = fg)
                    Row(Modifier.clickable { showConnection = true }.padding(vertical = 4.dp), verticalAlignment = Alignment.CenterVertically) {
                        Box(Modifier.size(5.dp).background(if (connection.title == "在你身边") accent else muted, CircleShape))
                        Spacer(Modifier.width(6.dp))
                        Text(connection.title,
                            fontSize = 11.sp, color = muted)
                    }
                }
                TextButton(onClick = { showHistory = true }) { Text("历史", color = muted, fontSize = 12.sp) }
                IconButton(onClick = { showSettings = true }, modifier = Modifier.semantics { contentDescription = "聊天设置" }) {
                    ChatGlyph("more", fg)
                }
            }
            Divider(color = line.copy(alpha = .55f), thickness = .5.dp)
            if (historyNotice.isNotBlank()) Text(historyNotice, color = scheme.error, fontSize = 12.sp,
                modifier = Modifier.fillMaxWidth().padding(horizontal = 20.dp, vertical = 8.dp))
            if (connection.title != "在你身边") {
                Row(Modifier.fillMaxWidth().background(soft).padding(horizontal = 20.dp, vertical = 8.dp), verticalAlignment = Alignment.CenterVertically) {
                    Text(connection.detail, color = muted, fontSize = 12.sp, lineHeight = 18.sp, modifier = Modifier.weight(1f))
                    if (connection.reconnect) TextButton(onClick = onReconnect) { Text("重新连接", fontSize = 12.sp) }
                }
            }

            if (messages.isEmpty()) {
                Column(Modifier.weight(1f).fillMaxWidth().verticalScroll(rememberScrollState()).padding(horizontal = 28.dp),
                    verticalArrangement = Arrangement.Center) {
                    Text("✳", fontSize = 34.sp, color = accent)
                    Spacer(Modifier.height(20.dp))
                    Text("今天，聊点什么？", color = fg, fontSize = 27.sp, lineHeight = 36.sp, fontWeight = FontWeight.Medium)
                    Spacer(Modifier.height(10.dp))
                    Text("聊聊日常，也照顾你的桌面。", color = muted, fontSize = 14.sp, lineHeight = 22.sp)
                    Spacer(Modifier.height(32.dp))
                    listOf("看看房间" to "屋里环境怎么样？", "陪我专注" to "我要写代码了", "和你聊聊" to "陪我聊聊今天吧。").forEach { (title, prompt) ->
                        Row(Modifier.fillMaxWidth().clip(RoundedCornerShape(14.dp)).clickable(enabled = connection.canSend) { send(prompt) }
                            .padding(vertical = 14.dp, horizontal = 4.dp), verticalAlignment = Alignment.CenterVertically) {
                            Text(title, color = fg, fontSize = 15.sp, modifier = Modifier.weight(1f))
                            ChatGlyph("diagonal", muted)
                        }
                        Divider(color = line, thickness = .5.dp)
                    }
                    Spacer(Modifier.height(24.dp))
                }
            } else {
                LazyColumn(state = listState, modifier = Modifier.weight(1f).fillMaxWidth(),
                    contentPadding = PaddingValues(horizontal = 20.dp, vertical = 24.dp),
                    verticalArrangement = Arrangement.spacedBy(26.dp)) {
                    items(messages, key = { it.id }) { msg ->
                        Column(Modifier.fillMaxWidth(), horizontalAlignment = if (msg.fromUser) Alignment.End else Alignment.Start) {
                            if (msg.fromUser) {
                                SelectionContainer {
                                    Text(msg.text, color = fg, fontSize = 15.sp, lineHeight = 24.sp,
                                        modifier = Modifier.widthIn(max = 300.dp).clip(RoundedCornerShape(20.dp,20.dp,5.dp,20.dp))
                                            .background(soft).padding(horizontal = 16.dp, vertical = 12.dp))
                                }
                            } else {
                                Text(companionName, color = accent, fontSize = 11.sp, fontWeight = FontWeight.Medium)
                                Spacer(Modifier.height(9.dp))
                                SelectionContainer {
                                    Text(msg.text, color = if (msg.isError) scheme.error else fg, fontSize = 16.sp, lineHeight = 27.sp)
                                }
                                if (msg.isError && msg.requestText.isNotBlank()) {
                                    TextButton(onClick = { retryMessageId = msg.id }, enabled = connection.canSend) { Text("重新发送", fontSize = 12.sp) }
                                }
                                if (msg.actions.isNotEmpty()) {
                                    Spacer(Modifier.height(10.dp))
                                    Text(msg.actions.joinToString(" · "), color = accent, fontSize = 12.sp, lineHeight = 19.sp)
                                }
                                if (!msg.pending || msg.speechDetail.isNotBlank()) {
                                    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                                        Text(when (msg.speechStatus) {
                                            "done" -> "已播报"
                                            "cancelled" -> "已停止播报"
                                            "playing" -> "正在说话…"
                                            "queued" -> "等待播报…"
                                            "synthesizing" -> msg.speechDetail.ifBlank { "正在准备声音…" }
                                            "sending" -> "准备播放…"
                                            else -> msg.speechDetail
                                        }, color = muted, fontSize = 11.sp, modifier = Modifier.weight(1f))
                                        if (!msg.pending) TextButton(onClick = {
                                            clipboard.setText(AnnotatedString(msg.text))
                                            Toast.makeText(context, "已复制", Toast.LENGTH_SHORT).show()
                                        }) { Text("复制", color = muted, fontSize = 11.sp) }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            Column(Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 8.dp)) {
                if (micRecognition != null && micRecognition.status != "done") {
                    Row(Modifier.fillMaxWidth().padding(bottom = 8.dp), verticalAlignment = Alignment.CenterVertically) {
                        Column(Modifier.weight(1f)) {
                            Text("桌宠语音", color = accent, fontSize = 11.sp)
                            Text(micRecognition.detail, color = muted, fontSize = 12.sp, lineHeight = 18.sp)
                        }
                        if (micRecognition.retryable) TextButton(onClick = onRetryMic) { Text("重试识别", fontSize = 12.sp) }
                    }
                }
                if (canStopSpeech) {
                    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.End) {
                        TextButton(onClick = onStopSpeech) { Text("■  停止播报", color = muted, fontSize = 12.sp) }
                    }
                }
                Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(24.dp)).background(soft)
                    .border(.5.dp, line, RoundedCornerShape(24.dp)).padding(horizontal = 6.dp, vertical = 4.dp)) {
                    TextField(value = input, onValueChange = { input = it.take(2000) },
                        placeholder = { Text(if (thinking) "继续发消息…" else "发消息…", fontSize = 15.sp) },
                        minLines = 1, maxLines = 5, modifier = Modifier.fillMaxWidth(),
                        colors = TextFieldDefaults.colors(focusedContainerColor = Color.Transparent, unfocusedContainerColor = Color.Transparent,
                            focusedIndicatorColor = Color.Transparent, unfocusedIndicatorColor = Color.Transparent),
                        keyboardOptions = KeyboardOptions(imeAction = ImeAction.Send),
                        keyboardActions = KeyboardActions(onSend = { submit() }))
                    Row(Modifier.fillMaxWidth().padding(start = 4.dp, end = 4.dp, bottom = 2.dp), verticalAlignment = Alignment.CenterVertically) {
                        TextButton(onClick = {
                            val intent = Intent(RecognizerIntent.ACTION_RECOGNIZE_SPEECH).apply {
                                putExtra(RecognizerIntent.EXTRA_LANGUAGE_MODEL, RecognizerIntent.LANGUAGE_MODEL_FREE_FORM)
                                putExtra(RecognizerIntent.EXTRA_LANGUAGE, "zh-CN")
                                putExtra(RecognizerIntent.EXTRA_PROMPT, "想说点什么？")
                            }
                            try { voiceLauncher.launch(intent) }
                            catch (_: ActivityNotFoundException) { Toast.makeText(context, "手机未安装语音识别服务", Toast.LENGTH_SHORT).show() }
                        }) { Text("语音输入", color = muted, fontSize = 12.sp) }
                        Spacer(Modifier.weight(1f))
                        if (input.length >= 1800) Text("${input.length}/2000", color = muted, fontSize = 11.sp)
                        IconButton(onClick = { submit() }, enabled = input.isNotBlank() && connection.canSend,
                            modifier = Modifier.size(44.dp).clip(CircleShape).background(if (input.isNotBlank() && connection.canSend) fg else line)
                                .semantics { contentDescription = "发送消息" }) {
                            ChatGlyph("send", if (input.isNotBlank() && connection.canSend) bg else muted)
                        }
                    }
                }
                Spacer(Modifier.height(4.dp))
            }
        }

        if (showHistory) {
            ModalBottomSheet(onDismissRequest = { showHistory = false }, containerColor = bg,
                sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true)) {
                Column(Modifier.fillMaxWidth().padding(horizontal = 24.dp).padding(bottom = 24.dp)) {
                    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                        Text("对话历史", color = fg, fontSize = 22.sp, modifier = Modifier.weight(1f))
                        TextButton(onClick = { onNewSession(); showHistory = false }) { Text("新对话") }
                    }
                    Text("聊天记录保存在本机", color = muted, fontSize = 12.sp)
                    Spacer(Modifier.height(16.dp))
                    if (sessions.isEmpty()) Text("还没有对话，开始聊聊吧。", color = muted, modifier = Modifier.padding(vertical = 24.dp))
                    LazyColumn(Modifier.fillMaxWidth().weight(1f, fill = false), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        items(sessions, key = { it.id }) { session ->
                            Row(Modifier.fillMaxWidth().clip(RoundedCornerShape(14.dp))
                                .background(if (session.id == activeSessionId) soft else Color.Transparent),
                                verticalAlignment = Alignment.CenterVertically) {
                                Column(Modifier.weight(1f).clickable { onSelectSession(session.id); showHistory = false }.padding(14.dp)) {
                                    Text(session.title, color = fg, fontSize = 15.sp, maxLines = 2)
                                    Spacer(Modifier.height(4.dp))
                                    Text(dateFormat.format(Date(session.updatedAt)) + if (session.id == activeSessionId) " · 当前对话" else "",
                                        color = muted, fontSize = 11.sp)
                                }
                                TextButton(onClick = { deleteSession = session }) { Text("删除", color = muted, fontSize = 12.sp) }
                            }
                        }
                    }
                }
            }
        }
        deleteSession?.let { session ->
            AlertDialog(onDismissRequest = { deleteSession = null }, title = { Text("删除这段对话？") },
                text = { Text("只删除本机保存的「${session.title}」及其消息，删除后无法恢复。") },
                confirmButton = { TextButton(onClick = { onDeleteSession(session.id); deleteSession = null }) { Text("删除") } },
                dismissButton = { TextButton(onClick = { deleteSession = null }) { Text("保留") } })
        }
        retryMessageId?.let { messageId ->
            AlertDialog(onDismissRequest = { retryMessageId = null }, title = { Text("重新发送这条消息？") },
                text = { Text("上次请求可能已经执行。重新发送可能再次执行设备操作，请确认后继续。") },
                confirmButton = { TextButton(enabled = connection.canSend, onClick = { onRetryMessage(messageId); retryMessageId = null; followLatest = true }) { Text("重新发送") } },
                dismissButton = { TextButton(onClick = { retryMessageId = null }) { Text("取消") } })
        }
        if (showConnection) AlertDialog(onDismissRequest = { showConnection = false },
            title = { Text(connection.title) }, text = { Text(connection.detail) },
            confirmButton = { TextButton(onClick = { showConnection = false }) { Text("知道了") } },
            dismissButton = { if (connection.reconnect) TextButton(onClick = { onReconnect(); showConnection = false }) { Text("重新连接") } })
        if (showSettings) {
            ModalBottomSheet(onDismissRequest = { showSettings = false }, containerColor = bg,
                sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true)) {
                Column(Modifier.fillMaxWidth().verticalScroll(rememberScrollState()).imePadding().padding(horizontal = 24.dp).padding(bottom = 28.dp)) {
                    Text("让它更像你的伙伴", fontSize = 22.sp, fontWeight = FontWeight.Medium, color = fg)
                    Spacer(Modifier.height(24.dp))
                    Text("伙伴名称", color = muted, fontSize = 12.sp)
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        OutlinedTextField(nameDraft, { nameDraft = it.take(12) }, singleLine = true,
                            modifier = Modifier.weight(1f), shape = RoundedCornerShape(14.dp))
                        TextButton(onClick = { onRename(nameDraft) }) { Text("保存") }
                    }
                    Spacer(Modifier.height(24.dp))
                    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                        Text("外观", color = fg, modifier = Modifier.weight(1f))
                        TextButton(onClick = onToggleTheme) { Text(if (dark) "切换到浅色" else "切换到深色") }
                    }
                    Spacer(Modifier.height(12.dp))
                    Text("说话语气", color = fg, fontWeight = FontWeight.Medium)
                    Text("你来选择，App 与桌宠麦克风保持一致。", color = muted, fontSize = 12.sp)
                    FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        listOf("calm" to "平稳", "happy" to "活泼", "gentle" to "柔和").forEach { (tone, label) ->
                            FilterChip(selected = speechTone == tone, onClick = { onSpeechToneChange(tone) }, label = { Text(label) })
                        }
                    }
                    TextButton(onClick = onRetrySync, contentPadding = PaddingValues(0.dp)) {
                        Text(voiceSyncStatus, fontSize = 12.sp, color = if (voiceSyncStatus.startsWith("已同步")) accent else muted)
                    }
                    Divider(Modifier.padding(vertical = 16.dp), color = line)
                    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                        Column(Modifier.weight(1f)) {
                            Text("长期记忆", color = fg)
                            Text("只记住你明确要求保存的内容", color = muted, fontSize = 12.sp)
                        }
                        TextButton(onClick = {
                            showSettings = false
                            showMemories = true
                            onRefreshMemories()
                        }) { Text("管理") }
                    }
                    Divider(Modifier.padding(vertical = 16.dp), color = line)
                    Text("桌边此刻", color = muted, fontSize = 12.sp)
                    Text(if (deviceState.online) String.format("%.1f°C   ·   湿度 %.0f%%   ·   AQI %d", deviceState.temp, deviceState.humidity, deviceState.aqi)
                        else "桌宠离线，环境信息暂不可用", color = fg, fontSize = 14.sp, modifier = Modifier.padding(vertical = 12.dp))
                    TextButton(onClick = { confirmClear = true }, enabled = messages.isNotEmpty()) { Text("清空当前对话", color = muted) }
                }
            }
        }
        if (showMemories && !showSettings) {
            MemorySheet(
                memories = memories, conflicts = memoryConflicts, status = memoryStatus, busy = memoryBusy,
                connected = connection.canSend, onDismiss = { showMemories = false },
                onRefresh = onRefreshMemories, onSave = onSaveMemory,
                onUpdate = onUpdateMemory, onDelete = onDeleteMemory, onClear = onClearMemories
            )
        }
        if (confirmClear) AlertDialog(onDismissRequest = { confirmClear = false },
            title = { Text("清空当前对话？") }, text = { Text("当前消息会被移除，正在进行的播报也会停止。") },
            confirmButton = { TextButton(onClick = { onClear(); confirmClear = false; showSettings = false }) { Text("清空") } },
            dismissButton = { TextButton(onClick = { confirmClear = false }) { Text("保留") } })
    }
}

@Composable
private fun ChatGlyph(kind: String, color: Color) {
    Canvas(Modifier.size(20.dp)) {
        val w = size.width
        val stroke = 1.8.dp.toPx()
        fun line(x1: Float, y1: Float, x2: Float, y2: Float) =
            drawLine(color, Offset(w*x1,w*y1), Offset(w*x2,w*y2), stroke, StrokeCap.Round)
        when (kind) {
            "more" -> listOf(.2f,.5f,.8f).forEach { drawCircle(color,1.7.dp.toPx(),Offset(w*it,w*.5f)) }
            "back" -> { line(.65f,.2f,.35f,.5f);line(.35f,.5f,.65f,.8f) }
            "send" -> { line(.5f,.82f,.5f,.18f);line(.22f,.46f,.5f,.18f);line(.5f,.18f,.78f,.46f) }
            else -> { line(.25f,.75f,.75f,.25f);line(.25f,.25f,.75f,.25f);line(.75f,.25f,.75f,.75f) }
        }
    }
}
