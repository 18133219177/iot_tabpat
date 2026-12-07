package com.example.esp32prov.ui

import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.togetherWith
import androidx.compose.runtime.*
import androidx.compose.material3.MaterialTheme
import com.example.esp32prov.ble.ProvisioningViewModel
import com.example.esp32prov.control.DeviceControlViewModel

/**
 * 路由分层（自上而下）：
 *   设备页（概览 / 灯光控制 / 环境联动 / 设置）  ← controlId != null
 *   配网页                                      ← BLE 已选设备（device != null）
 *   BLE 扫描页                                  ← showBleScan
 *   首页 · 我的设备                              ← 默认，应用启动第一屏
 */
@Composable
fun Esp32App(
    provision: ProvisioningViewModel,
    control: DeviceControlViewModel,
    onScan: () -> Unit,
    onStart: () -> Unit,
    onScanWifi: () -> Unit,
    onThemeColor: (Int) -> Unit
) {
    val session = provision.session
    val controlId = control.controlId
    val device = session.device
    var subScreen by remember { mutableStateOf("overview") } // 设备页内的子页面
    var showBleScan by remember { mutableStateOf(false) }    // 是否在 BLE 扫描页

    LaunchedEffect(controlId) {
        subScreen = "overview" // 切换设备时回到概览
    }
    LaunchedEffect(device) {
        // 配网流程结束（退出配网页）后回到首页
        if (device == null) showBleScan = false
    }
    LaunchedEffect(control.darkTheme, subScreen) {
        onThemeColor(if (subScreen == "ai") {
            if (control.darkTheme) 0xFF171819.toInt() else 0xFFFAFAF8.toInt()
        } else if (control.darkTheme) 0xFF0E0F12.toInt() else 0xFFF4F5F7.toInt())
    }

    // 返回逻辑与渲染顺序保持一致：子页 → 概览 → 首页 / 配网页 → 扫描页 → 首页
    BackHandler(enabled = controlId != null || device != null || showBleScan) {
        when {
            controlId != null && subScreen != "overview" -> subScreen = "overview"
            controlId != null -> control.close()
            device != null -> session.disconnectAndReset()
            showBleScan -> { session.stopScan(); showBleScan = false }
        }
    }

    // 当前页面标识（用于驱动切换动画）；设备页带上 id，避免动画期间状态丢失
    val screenKey = when {
        controlId != null -> "device|$controlId|$subScreen"
        device != null -> "provision"
        showBleScan -> "scan"
        else -> "home"
    }

    MaterialTheme {
        AnimatedContent(
            targetState = screenKey,
            transitionSpec = {
                (fadeIn(tween(220)) + scaleIn(initialScale = 0.98f, animationSpec = tween(220))) togetherWith
                    fadeOut(tween(160))
            },
            label = "screen"
        ) { key ->
            when {
                key.startsWith("device|") -> {
                    val parts = key.split("|")
                    val id = parts.getOrNull(1).orEmpty()
                    val sub = parts.getOrNull(2) ?: "overview"
                    val state = control.deviceState
                    when (sub) {
                        "control" -> DeviceScreen(
                            deviceId = id, online = state.online, mqttConnected = control.mqttConnected,
                            mode = control.shownMode, brightness = control.shownBrightness,
                            rgbHex = state.rgb, rssi = state.rssi, lastUpdateAt = control.lastStateAt,
                            syncing = control.syncing, dark = control.darkTheme,
                            stateHistory = control.stateHistory,
                            onCommand = control::sendMode, onBrightness = control::sendBrightness,
                            onToggleTheme = control::toggleTheme, onApplyColor = control::sendMode,
                            onBack = { subScreen = "overview" }
                        )
                        "envlink" -> EnvLinkScreen(
                            currentMode = state.mode,
                            dark = control.darkTheme,
                            onSetMode = { mode -> control.sendMode(mode.toString()) },
                            onBack = { subScreen = "overview" }
                        )
                        "ai" -> AiChatScreen(
                            deviceState = state,
                            messages = control.aiMessages,
                            sessions = control.chatSessions,
                            activeSessionId = control.activeChatId,
                            onNewSession = control::newChat,
                            onSelectSession = control::selectChat,
                            onDeleteSession = control::deleteChat,
                            onRetryMessage = control::retryAiMessage,
                            connection = control.chatConnection,
                            onReconnect = control::reconnectChat,
                            historyNotice = control.historyNotice,
                            speechTone = control.speechTone,
                            onSpeechToneChange = control::selectSpeechTone,
                            companionName = control.companionName,
                            onRename = control::renameCompanion,
                            voiceSyncStatus = control.voiceSyncStatus,
                            onRetrySync = control::syncVoiceSetting,
                            memories = control.memories,
                            memoryStatus = control.memoryStatus,
                            memoryConflicts = control.memoryConflicts,
                            memoryBusy = control.memoryBusy,
                            onRefreshMemories = control::refreshMemories,
                            onSaveMemory = control::saveMemory,
                            onUpdateMemory = control::updateMemory,
                            onDeleteMemory = control::deleteMemory,
                            onClearMemories = control::clearMemories,
                            micRecognition = control.micRecognition,
                            onRetryMic = control::retryMicRecognition,
                            onToggleTheme = control::toggleTheme,
                            canStopSpeech = control.canStopSpeech,
                            onStopSpeech = control::stopAiSpeech,
                            thinking = control.aiThinking,
                            dark = control.darkTheme,
                            onSend = control::sendAiMessage,
                            onClear = control::clearAiChat,
                            onBack = { subScreen = "overview" }
                        )
                        "pet" -> PetScreen(
                            online = state.online,
                            power = control.shownPower,
                            volume = control.shownVolume,
                            page = control.shownPage,
                            face = control.shownFace,
                            activeFace = state.activeFace,
                            syncing = control.syncing,
                            dark = control.darkTheme,
                            onPower = control::sendPower,
                            onVolume = control::sendVolume,
                            onPage = control::sendPage,
                            onFace = control::sendFace,
                            onPoke = control::sendPoke,
                            onBack = { subScreen = "overview" }
                        )
                        "settings" -> SettingsScreen(
                            deviceId = id, online = state.online,
                            mqttConnected = control.mqttConnected, firmware = state.firmware,
                            otaProgress = state.otaProgress, dark = control.darkTheme,
                            onUpgrade = { control.sendOta(DeviceControlViewModel.OTA_FIRMWARE_URL, DeviceControlViewModel.OTA_SIG_URL) },
                            onBack = { subScreen = "overview" }
                        )
                        else -> OverviewScreen(
                            deviceId = id, online = state.online, power = control.shownPower, rgbHex = state.rgb,
                            temp = state.temp, humidity = state.humidity, tvoc = state.tvoc,
                            eco2 = state.eco2, aqi = state.aqi, dark = control.darkTheme,
                            onTogglePower = { control.sendPower(!control.shownPower) },
                            onOpenAi = { subScreen = "ai" },
                            onOpenPet = { subScreen = "pet" },
                            onOpenControl = { subScreen = "control" },
                            onOpenEnvLink = { subScreen = "envlink" },
                            onOpenSettings = { subScreen = "settings" },
                            onBack = control::close
                        )
                    }
                }
                key == "provision" -> ProvisionScreen(
                    deviceName = session.deviceLabel(), stage = session.stage, error = session.errorText,
                    ip = session.ipAddress, deviceId = session.deviceId, mtu = session.mtu, logs = session.logs,
                    ssid = provision.ssid, password = provision.password,
                    wifiNetworks = provision.wifiNetworks, wifiScanning = provision.wifiScanning,
                    onSsidChange = { provision.ssid = it }, onPasswordChange = { provision.password = it },
                    onScanWifi = onScanWifi, onSelectNetwork = provision::selectNetwork,
                    onStart = onStart,
                    onOpenControl = { session.deviceId?.let { devId ->
                        session.disconnectAndReset()
                        provision.password = ""
                        control.open(devId)
                    } },
                    onBack = { session.disconnectAndReset(); provision.password = "" }
                )
                key == "scan" -> ScanScreen(
                    scanning = session.isScanning, results = session.scanResults,
                    savedIds = emptyList(), // 已配网设备在首页展示，扫描页只负责发现新设备
                    onOpenSaved = { id -> control.open(id) },
                    onScanClick = onScan, onDeviceClick = session::selectDevice
                )
                else -> HomeScreen(
                    savedIds = provision.savedDevices,
                    dark = control.darkTheme,
                    onOpenDevice = { id -> control.open(id) },
                    onAddDevice = { showBleScan = true }
                )
            }
        }
    }
}
