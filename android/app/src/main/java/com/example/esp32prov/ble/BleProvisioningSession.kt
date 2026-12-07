@file:Suppress("DEPRECATION")
package com.example.esp32prov.ble

import android.annotation.SuppressLint
import android.bluetooth.BluetoothDevice
import android.content.BroadcastReceiver
import android.content.Intent
import android.content.IntentFilter
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothStatusCodes
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothGattDescriptor
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothProfile
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.Context
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.widget.Toast
import androidx.compose.runtime.*
import java.util.UUID

/** Main-thread confined owner of scanning, GATT and provisioning operations. */
class BleProvisioningSession(private val context: Context, private val onDeviceId: (String) -> Unit) {
    companion object {
        private val PROV_SERVICE = UUID.fromString("0000fff0-0000-1000-8000-00805f9b34fb")
        private val CHAR_WRITE = UUID.fromString("0000fff1-0000-1000-8000-00805f9b34fb")
        private val CHAR_NOTIFY = UUID.fromString("0000fff2-0000-1000-8000-00805f9b34fb")
        private val CCCD_UUID = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")
        private const val TARGET_MTU = 247
        const val SCAN_PERIOD_MS = 8_000L
    }

    private val mainHandler = Handler(Looper.getMainLooper())
    private val bluetoothManager by lazy {
        context.getSystemService(Context.BLUETOOTH_SERVICE) as BluetoothManager
    }
    private val bluetoothAdapter by lazy { bluetoothManager.adapter }

    // just works 配对：固件写特征要求加密，写凭据前必须先配对，监听 bond state
    private val bondReceiver = object : BroadcastReceiver() {
        override fun onReceive(ctx: Context, intent: Intent) {
            @Suppress("DEPRECATION")
            val dev = intent.getParcelableExtra<BluetoothDevice>(BluetoothDevice.EXTRA_DEVICE) ?: return
            when (intent.action) {
                BluetoothDevice.ACTION_PAIRING_REQUEST -> {
                    // MIUI 有时不弹确认框，反射自动确认 just works 配对
                    onMain { autoConfirmPairing(dev) }
                }
                BluetoothDevice.ACTION_BOND_STATE_CHANGED -> {
                    val state = intent.getIntExtra(BluetoothDevice.EXTRA_BOND_STATE, BluetoothDevice.ERROR)
                    onMain {
                        if (dev.address != device?.address) return@onMain
                        if (stage == ProvisioningStage.FAILED || stage == ProvisioningStage.SUCCESS) return@onMain
                        if (state == BluetoothDevice.BOND_BONDED) {
                            log("配对成功")
                            continueAfterBond()
                        }
                    }
                }
            }
        }
    }

    /** 反射调用隐藏 API setPairingConfirmation，自动确认 just works 配对（绕过系统弹框）。 */
    @SuppressLint("MissingPermission")
    private fun autoConfirmPairing(dev: BluetoothDevice) {
        try {
            val m = BluetoothDevice::class.java.getMethod("setPairingConfirmation", Boolean::class.javaPrimitiveType)
            m.invoke(dev, true)
            log("已自动确认配对")
        } catch (e: Exception) {
            log("自动确认失败: ${e.message}")
        }
    }

    // ---- Compose 状态（只在主线程改） ----
    val scanResults = mutableStateListOf<ScanResult>()
    var isScanning by mutableStateOf(false)
        private set
    var device by mutableStateOf<BluetoothDevice?>(null)
        private set
    var stage by mutableStateOf(ProvisioningStage.IDLE)
        private set
    var errorText by mutableStateOf<String?>(null)
        private set
    var ipAddress by mutableStateOf<String?>(null)
        private set
    /** 设备 id（Wi-Fi MAC 后三字节），配网成功后由设备推送 "ID xxxxxx" */
    var deviceId by mutableStateOf<String?>(null)
        private set
    var mtu by mutableStateOf(0)
        private set
    val logs = mutableStateListOf<String>()
    private var ssid by mutableStateOf("")
    private var password by mutableStateOf("")

    // ---- BLE ----
    private var gatt: BluetoothGatt? = null
    private var writeChar: BluetoothGattCharacteristic? = null
    private var notifyChar: BluetoothGattCharacteristic? = null
    private val commands = ArrayDeque<String>()
    private var stageTimeout: Runnable? = null
    private var sentPayload: String? = null

    private val stopScanRunnable = Runnable { stopScan() }

    // ---------------------------------------------------------------- 扫描

    private val scanCallback = object : ScanCallback() {
        @SuppressLint("MissingPermission")
        override fun onScanResult(callbackType: Int, result: ScanResult) = onMain {
            if (!isScanning) return@onMain
            val record = result.scanRecord
            val name = record?.deviceName ?: runCatching { result.device.name }.getOrNull()
            val advertisesService = record?.serviceUuids?.any { it.uuid == PROV_SERVICE } == true
            val isProvDevice = advertisesService || (name?.contains("ESP32", ignoreCase = true) == true)
            if (!isProvDevice) return@onMain
            val index = scanResults.indexOfFirst { it.device.address == result.device.address }
            if (index < 0) scanResults.add(result) else scanResults[index] = result
        }

        override fun onScanFailed(errorCode: Int) = onMain {
            isScanning = false
            log("扫描失败：errorCode=$errorCode")
        }
    }

    @SuppressLint("MissingPermission")
    fun startScan() {
        if (isScanning) return
        val adapter = bluetoothAdapter ?: run { toast("此设备不支持蓝牙"); return }
        if (!adapter.isEnabled) { toast("请先打开蓝牙"); return }
        scanResults.clear()
        isScanning = true
        val scanner = adapter.bluetoothLeScanner ?: run { toast("扫描器不可用"); isScanning = false; return }
        try { scanner.startScan(
            null,
            ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build(),
            scanCallback
        ) } catch (e: SecurityException) { isScanning = false; toast("蓝牙权限不足"); return }
        mainHandler.removeCallbacks(stopScanRunnable)
        mainHandler.postDelayed(stopScanRunnable, SCAN_PERIOD_MS)
    }

    @SuppressLint("MissingPermission")
    fun stopScan() {
        if (!isScanning) return
        runCatching { bluetoothAdapter?.bluetoothLeScanner?.stopScan(scanCallback) }
        mainHandler.removeCallbacks(stopScanRunnable)
        isScanning = false
    }

    // ---------------------------------------------------------------- 配网流程

    @SuppressLint("MissingPermission")
    fun startProvisioning(target: BluetoothDevice, wifiName: String, wifiPass: String) {
        stopScan()
        closeGatt()
        device = target
        ssid = wifiName
        password = wifiPass
        ipAddress = null
        deviceId = null
        errorText = null
        mtu = 0
        logs.clear()
        commands.clear()
        log("开始配网：${deviceLabel()}")
        moveTo(ProvisioningStage.CONNECTING)
        armStageTimeout(12_000L, "连接超时：手机没连上设备")
        runCatching {
            val filter = IntentFilter()
            filter.addAction(BluetoothDevice.ACTION_BOND_STATE_CHANGED)
            filter.addAction(BluetoothDevice.ACTION_PAIRING_REQUEST)
            context.registerReceiver(bondReceiver, filter)
        }
        try {
            gatt = target.connectGatt(context, false, gattCallback, BluetoothDevice.TRANSPORT_LE)
            if (gatt == null) fail("无法创建 GATT 连接")
        } catch (e: SecurityException) { fail("蓝牙权限不足，请返回扫描页重新授权") }
    }

    private val gattCallback = object : BluetoothGattCallback() {
        @SuppressLint("MissingPermission")
        override fun onConnectionStateChange(g: BluetoothGatt, status: Int, newState: Int) = onMain {
            if (g !== gatt) return@onMain
            if (newState == BluetoothProfile.STATE_CONNECTED && status == BluetoothGatt.GATT_SUCCESS) {
                cancelStageTimeout()
                val dev = device
                if (dev != null && dev.bondState != BluetoothDevice.BOND_BONDED) {
                    log("已连接，发起配对（just works）")
                    armStageTimeout(15_000L, "配对超时")
                    try {
                        if (!dev.createBond()) log("createBond 返回 false，等待配对结果")
                    } catch (e: SecurityException) {
                        log("createBond 异常，直接继续")
                        continueAfterBond()
                    }
                } else {
                    log("已配对，协商 MTU")
                    continueAfterBond()
                }
                return@onMain
            }
            if (newState == BluetoothProfile.STATE_DISCONNECTED || status != BluetoothGatt.GATT_SUCCESS) {
                log("连接断开：status=$status newState=$newState")
                if (stage == ProvisioningStage.WAITING) {
                    fail("连接已断开（status=$status），未收到设备结果")
                } else if (stage != ProvisioningStage.SUCCESS && stage != ProvisioningStage.FAILED) {
                    fail("连接失败：status=$status（${statusHint(status)}）")
                }
                closeGatt()
            }
        }

        @SuppressLint("MissingPermission")
        override fun onMtuChanged(g: BluetoothGatt, newMtu: Int, status: Int) = onMain {
            if (g !== gatt || stage != ProvisioningStage.CONNECTING) return@onMain
            if (status != BluetoothGatt.GATT_SUCCESS) { fail("MTU 协商失败：status=$status"); return@onMain }
            mtu = newMtu
            log("MTU = $newMtu（status=$status）")
            cancelStageTimeout()
            moveTo(ProvisioningStage.DISCOVERING)
            armStageTimeout(12_000L, "服务发现超时")
            if (!g.discoverServices()) fail("无法开始服务发现")
        }

        override fun onServicesDiscovered(g: BluetoothGatt, status: Int) = onMain {
            if (g !== gatt || stage != ProvisioningStage.DISCOVERING) return@onMain
            cancelStageTimeout()
            if (status != BluetoothGatt.GATT_SUCCESS) {
                fail("服务发现失败：status=$status（${statusHint(status)}）")
                return@onMain
            }
            val service = g.getService(PROV_SERVICE)
            if (service == null) {
                fail("设备上没有 0xFFF0 服务，确认固件是 ble-prov / ble-prov-mqtt")
                return@onMain
            }
            writeChar = service.getCharacteristic(CHAR_WRITE)
            notifyChar = service.getCharacteristic(CHAR_NOTIFY)
            val w = writeChar
            val n = notifyChar
            if (w == null || n == null) {
                fail("服务里缺 0xFFF1 或 0xFFF2")
                return@onMain
            }
            if (w.properties and BluetoothGattCharacteristic.PROPERTY_WRITE == 0 ||
                n.properties and BluetoothGattCharacteristic.PROPERTY_NOTIFY == 0) {
                fail("设备特征不支持要求的 write / notify"); return@onMain
            }
            log("服务就绪：写=${w.uuid.toString().take(8)} 通知=${n.uuid.toString().take(8)}")
            moveTo(ProvisioningStage.SUBSCRIBING)
            armStageTimeout(12_000L, "订阅通知超时")
            enableNotifications(g, n)
        }

        override fun onDescriptorWrite(g: BluetoothGatt, descriptor: BluetoothGattDescriptor, status: Int) = onMain {
            if (g !== gatt) return@onMain
            if (stage != ProvisioningStage.SUBSCRIBING || descriptor.uuid != CCCD_UUID) return@onMain
            cancelStageTimeout()
            if (status != BluetoothGatt.GATT_SUCCESS) {
                fail("订阅通知失败：status=$status（${statusHint(status)}）")
                return@onMain
            }
            log("通知已订阅，开始写入凭据")
            enqueueCommands()
            armStageTimeout(15_000L, "发送凭据超时")
            sendNextCommand()
        }

        override fun onCharacteristicWrite(g: BluetoothGatt, c: BluetoothGattCharacteristic, status: Int) = onMain {
            if (g !== gatt) return@onMain
            if (c !== writeChar || sentPayload == null || stage == ProvisioningStage.FAILED) return@onMain
            if (status != BluetoothGatt.GATT_SUCCESS) {
                fail("写入失败：status=$status（${statusHint(status)}）")
                return@onMain
            }
            val payload = sentPayload ?: return@onMain
            sentPayload = null
            log("已发送：${ProvisioningProtocol.mask(payload)}")
            if (payload == "C") {
                if (stage == ProvisioningStage.SUCCESS) return@onMain
                moveTo(ProvisioningStage.WAITING)
                armStageTimeout(30_000L, "等待超时：设备没有返回 CONNECTED（检查热点名/密码/是否 2.4G）")
            } else {
                sendNextCommand()
            }
        }

        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic, value: ByteArray) {
            val text = String(value, Charsets.UTF_8)
            onMain { if (g === gatt && c === notifyChar) handleNotification(text) }
        }

        @Deprecated("Android 12 and below")
        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic) {
            val text = c.value?.let { String(it, Charsets.UTF_8) } ?: ""
            onMain { if (g === gatt && c === notifyChar) handleNotification(text) }
        }
    }

    private fun enqueueCommands() {
        commands.clear()
        commands.addAll(ProvisioningProtocol.commands(ssid, password))
    }

    @SuppressLint("MissingPermission")
    private fun sendNextCommand() {
        if (stage == ProvisioningStage.FAILED || stage == ProvisioningStage.SUCCESS) return
        val next = commands.removeFirstOrNull() ?: return
        val g = gatt ?: run { fail("连接已断开"); return }
        val c = writeChar ?: run { fail("写特征不存在"); return }
        val bytes = next.toByteArray(Charsets.UTF_8)
        if (mtu > 0 && bytes.size > mtu - 3) {
            fail("凭据太长：${bytes.size} 字节超过 MTU($mtu) 上限，请缩短 SSID/密码")
            return
        }
        when {
            next.startsWith("S:") -> moveTo(ProvisioningStage.SENDING_SSID)
            next.startsWith("P:") -> moveTo(ProvisioningStage.SENDING_PASS)
            next == "C" -> moveTo(ProvisioningStage.COMMITTING)
        }
        sentPayload = next
        val ok = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            g.writeCharacteristic(c, bytes, BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT) == BluetoothStatusCodes.SUCCESS
        } else {
            c.value = bytes
            c.writeType = BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT
            g.writeCharacteristic(c)
        }
        if (!ok) fail("写入请求被系统拒绝（可能连接已失效）")
    }

    @SuppressLint("MissingPermission")
    private fun continueAfterBond() {
        val g = gatt ?: run { fail("连接已断开"); return }
        cancelStageTimeout()
        log("协商 MTU")
        armStageTimeout(12_000L, "MTU 协商超时")
        if (!g.requestMtu(TARGET_MTU)) fail("MTU 请求被系统拒绝")
    }

    @SuppressLint("MissingPermission")
    private fun enableNotifications(g: BluetoothGatt, c: BluetoothGattCharacteristic) {
        if (!g.setCharacteristicNotification(c, true)) {
            fail("无法打开本地通知开关")
            return
        }
        val cccd = c.getDescriptor(CCCD_UUID) ?: run { fail("0xFFF2 没有 CCCD 描述符"); return }
        val ok = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            g.writeDescriptor(cccd, BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE) == BluetoothStatusCodes.SUCCESS
        } else {
            cccd.value = BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE
            g.writeDescriptor(cccd)
        }
        if (!ok) fail("订阅请求被系统拒绝")
    }

    private fun handleNotification(raw: String) {
        if (stage == ProvisioningStage.FAILED || stage == ProvisioningStage.IDLE) return
        log("← ${raw.trim()}")
        when (val event = ProvisioningProtocol.parse(raw)) {
            is ProvisioningProtocol.Event.Connected -> {
                cancelStageTimeout()
                ipAddress = event.ip
                moveTo(ProvisioningStage.SUCCESS)
            }
            ProvisioningProtocol.Event.Connecting -> if (stage != ProvisioningStage.SUCCESS) {
                moveTo(ProvisioningStage.WAITING)
                armStageTimeout(30_000L, "等待超时：设备没有返回 CONNECTED")
            }
            is ProvisioningProtocol.Event.DeviceId -> {
                deviceId = event.id
                onDeviceId(event.id)
            }
            is ProvisioningProtocol.Event.Error -> fail(event.reason)
            ProvisioningProtocol.Event.Unknown -> Unit
        }
    }

    // ---------------------------------------------------------------- 状态与超时

    private fun moveTo(next: ProvisioningStage) {
        stage = next
        log("· ${next.label}")
    }

    private fun fail(reason: String) {
        cancelStageTimeout()
        errorText = reason
        stage = ProvisioningStage.FAILED
        log("✗ $reason")
        closeGatt()
    }

    private fun armStageTimeout(timeoutMs: Long, message: String) {
        cancelStageTimeout()
        val r = Runnable {
            if (stage != ProvisioningStage.SUCCESS && stage != ProvisioningStage.FAILED) {
                fail(message)
                closeGatt()
            }
        }
        stageTimeout = r
        mainHandler.postDelayed(r, timeoutMs)
    }

    private fun cancelStageTimeout() {
        stageTimeout?.let { mainHandler.removeCallbacks(it) }
        stageTimeout = null
    }

    @SuppressLint("MissingPermission")
    private fun closeGatt() {
        cancelStageTimeout()
        runCatching { context.unregisterReceiver(bondReceiver) }
        val previous = gatt
        gatt = null // Invalidate before disconnect can deliver another callback.
        writeChar = null
        notifyChar = null
        sentPayload = null
        commands.clear()
        password = ""
        runCatching { previous?.disconnect() }
        runCatching { previous?.close() }
    }

    @SuppressLint("MissingPermission")
    fun disconnectAndReset() {
        closeGatt()
        device = null
        stage = ProvisioningStage.IDLE
        errorText = null
        ipAddress = null
        deviceId = null
        commands.clear()
    }


    @SuppressLint("MissingPermission")
    fun deviceLabel(): String = runCatching { device?.address }.getOrNull() ?: "ESP32"

    fun selectDevice(target: BluetoothDevice) {
        stopScan()
        disconnectAndReset()
        device = target
        logs.clear()
    }

    fun close() {
        stopScan()
        closeGatt()
        mainHandler.removeCallbacksAndMessages(null)
    }

    private fun log(message: String) {
        logs.add(0, message)
        if (logs.size > 80) logs.removeAt(logs.lastIndex)
    }

    private fun toast(message: String) {
        android.widget.Toast.makeText(context, message, android.widget.Toast.LENGTH_SHORT).show()
    }

    private fun onMain(block: () -> Unit) {
        val guarded = Runnable {
            try { block() }
            catch (e: SecurityException) {
                stopScan()
                fail("蓝牙权限不可用，请返回扫描页重新授权")
            }
        }
        if (Looper.myLooper() == Looper.getMainLooper()) guarded.run() else mainHandler.post(guarded)
    }

}

private fun statusHint(status: Int) = "GATT 状态 $status，需要结合回调与设备日志定位"
