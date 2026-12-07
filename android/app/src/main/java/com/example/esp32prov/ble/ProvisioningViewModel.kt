package com.example.esp32prov.ble

import android.app.Application
import android.content.Context
import android.net.wifi.WifiManager
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import androidx.compose.runtime.*
import com.example.esp32prov.data.DevicePreferences
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/** 附近 WiFi 条目 */
data class WifiNetwork(val ssid: String, val rssi: Int, val secured: Boolean)

/** Survives Activity recreation; the session never retains an Activity. */
class ProvisioningViewModel(application: Application) : AndroidViewModel(application) {
    private val preferences = DevicePreferences(application)
    var savedDeviceId by mutableStateOf(preferences.deviceId)
        private set
    var savedDevices by mutableStateOf(preferences.deviceIds.toList())
        private set
    var ssid by mutableStateOf("")
    var password by mutableStateOf("")
    var wifiNetworks by mutableStateOf<List<WifiNetwork>>(emptyList())
        private set
    var wifiScanning by mutableStateOf(false)
        private set

    private val wifiManager = application.getSystemService(Context.WIFI_SERVICE) as WifiManager

    val session = BleProvisioningSession(application) { id ->
        preferences.deviceId = id
        savedDeviceId = id
        savedDevices = preferences.deviceIds.toList()
    }

    fun start() {
        session.device?.let { session.startProvisioning(it, ssid, password) }
    }

    /** 扫描附近 WiFi：去重 + 按信号排序 + 识别加密。 */
    fun scanWifi() {
        if (wifiScanning) return
        android.util.Log.d("WifiScan", "scanWifi called")
        wifiScanning = true
        // startScan 在部分机型（如 MIUI）会返回 false，但系统侧常有缓存结果，照样读
        try {
            wifiManager.startScan()
        } catch (e: SecurityException) {
            android.util.Log.e("WifiScan", "startScan SecurityException: ${e.message}")
        }
        viewModelScope.launch {
            delay(3000)
            val results = try {
                wifiManager.scanResults
            } catch (e: SecurityException) {
                android.util.Log.e("WifiScan", "scanResults SecurityException: ${e.message}")
                emptyList()
            }
            android.util.Log.d("WifiScan", "scan results count: ${results.size}")
            wifiNetworks = results
                .filter { it.SSID.isNotBlank() }
                .distinctBy { it.SSID }
                .sortedByDescending { it.level }
                .map {
                    val secured = it.capabilities.contains("WPA") ||
                        it.capabilities.contains("WEP") ||
                        it.capabilities.contains("EAP")
                    WifiNetwork(it.SSID, it.level, secured)
                }
            wifiScanning = false
        }
    }

    /** 点选 WiFi：SSID 自动填入；开放网络清空密码。 */
    fun selectNetwork(network: WifiNetwork) {
        ssid = network.ssid
        if (!network.secured) password = ""
    }

    override fun onCleared() {
        session.close()
        password = ""
    }
}
