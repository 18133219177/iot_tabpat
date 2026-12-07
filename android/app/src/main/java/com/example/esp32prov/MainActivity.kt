@file:Suppress("DEPRECATION")
package com.example.esp32prov

import android.Manifest
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothManager
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import android.os.Bundle
import android.widget.Toast
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.core.content.ContextCompat
import androidx.lifecycle.ViewModelProvider
import com.example.esp32prov.ble.ProvisioningViewModel
import com.example.esp32prov.control.DeviceControlViewModel
import com.example.esp32prov.ui.Esp32App

/** Android entry point: permission/system dialogs and ViewModel composition. */
class MainActivity : ComponentActivity() {
    private var pendingProvision = false
    private val bluetoothAdapter by lazy { getSystemService(BluetoothManager::class.java).adapter }
    private val provision by lazy { ViewModelProvider(this)[ProvisioningViewModel::class.java] }
    private val control by lazy { ViewModelProvider(this)[DeviceControlViewModel::class.java] }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        pendingProvision = savedInstanceState?.getBoolean("pending_provision") ?: false
        val enableBluetoothLauncher = registerForActivityResult(
            ActivityResultContracts.StartActivityForResult()
        ) {
            if (bluetoothAdapter?.isEnabled == true) {
                continueBluetoothAction()
            } else {
                toast("蓝牙未开启")
            }
        }
        val permissionLauncher = registerForActivityResult(
            ActivityResultContracts.RequestMultiplePermissions()
        ) { result ->
            if (result.values.all { it }) {
                if (bluetoothAdapter?.isEnabled == true) continueBluetoothAction()
                else enableBluetoothLauncher.launch(Intent(BluetoothAdapter.ACTION_REQUEST_ENABLE))
            } else {
                toast("缺少蓝牙权限，无法扫描设备")
            }
        }
        val wifiPermissionLauncher = registerForActivityResult(
            ActivityResultContracts.RequestMultiplePermissions()
        ) { result ->
            if (result.values.all { it }) provision.scanWifi()
            else toast("缺少 WiFi 扫描权限")
        }

        setContent {
            Esp32App(provision, control, onScan = {
                pendingProvision = false
                if (provision.session.isScanning) provision.session.stopScan()
                else if (requestPermissions(permissionLauncher)) {
                    if (bluetoothAdapter?.isEnabled == true) provision.session.startScan()
                    else enableBluetoothLauncher.launch(Intent(BluetoothAdapter.ACTION_REQUEST_ENABLE))
                }
            }, onStart = {
                pendingProvision = true
                if (requestPermissions(permissionLauncher)) {
                    if (bluetoothAdapter?.isEnabled == true) continueBluetoothAction()
                    else enableBluetoothLauncher.launch(Intent(BluetoothAdapter.ACTION_REQUEST_ENABLE))
                }
            }, onScanWifi = {
                if (requestWifiPermission(wifiPermissionLauncher)) provision.scanWifi()
            }, onThemeColor = {
                window.navigationBarColor = it
                window.statusBarColor = it
                val light = androidx.core.graphics.ColorUtils.calculateLuminance(it) > .5
                androidx.core.view.WindowCompat.getInsetsController(window, window.decorView).apply {
                    isAppearanceLightStatusBars = light
                    isAppearanceLightNavigationBars = light
                }
            })
        }
    }
    override fun onSaveInstanceState(outState: Bundle) {
        outState.putBoolean("pending_provision", pendingProvision)
        super.onSaveInstanceState(outState)
    }

    private fun continueBluetoothAction() {
        if (pendingProvision) provision.start() else provision.session.startScan()
        pendingProvision = false
    }
    private fun requestPermissions(
        launcher: androidx.activity.result.ActivityResultLauncher<Array<String>>
    ): Boolean {
        val required = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            arrayOf(
                Manifest.permission.BLUETOOTH_SCAN,
                Manifest.permission.BLUETOOTH_CONNECT
            )
        } else {
            arrayOf(Manifest.permission.ACCESS_FINE_LOCATION)
        }
        val missing = required.filter {
            ContextCompat.checkSelfPermission(this, it) != PackageManager.PERMISSION_GRANTED
        }
        if (missing.isNotEmpty()) launcher.launch(missing.toTypedArray())
        return missing.isEmpty()
    }

    private fun requestWifiPermission(
        launcher: androidx.activity.result.ActivityResultLauncher<Array<String>>
    ): Boolean {
        // MIUI 等机型在 Android 13+ 仍要求位置权限，故一并请求
        val required = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            arrayOf(
                Manifest.permission.NEARBY_WIFI_DEVICES,
                Manifest.permission.ACCESS_FINE_LOCATION
            )
        } else {
            arrayOf(Manifest.permission.ACCESS_FINE_LOCATION)
        }
        val missing = required.filter {
            ContextCompat.checkSelfPermission(this, it) != PackageManager.PERMISSION_GRANTED
        }
        if (missing.isNotEmpty()) launcher.launch(missing.toTypedArray())
        return missing.isEmpty()
    }

    private fun toast(message: String) = Toast.makeText(this, message, Toast.LENGTH_SHORT).show()
}
