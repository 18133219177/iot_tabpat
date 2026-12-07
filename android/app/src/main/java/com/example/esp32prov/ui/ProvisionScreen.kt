package com.example.esp32prov.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.example.esp32prov.ble.ProvisioningStage
import com.example.esp32prov.ble.WifiNetwork

@Composable
fun ProvisionScreen(
    deviceName: String,
    stage: ProvisioningStage,
    error: String?,
    ip: String?,
    deviceId: String?,
    mtu: Int,
    logs: List<String>,
    ssid: String,
    password: String,
    wifiNetworks: List<WifiNetwork>,
    wifiScanning: Boolean,
    onSsidChange: (String) -> Unit,
    onPasswordChange: (String) -> Unit,
    onScanWifi: () -> Unit,
    onSelectNetwork: (WifiNetwork) -> Unit,
    onStart: () -> Unit,
    onOpenControl: () -> Unit,
    onBack: () -> Unit
) {
    val running = stage == ProvisioningStage.CONNECTING ||
        stage == ProvisioningStage.DISCOVERING ||
        stage == ProvisioningStage.SUBSCRIBING ||
        stage == ProvisioningStage.SENDING_SSID ||
        stage == ProvisioningStage.SENDING_PASS ||
        stage == ProvisioningStage.COMMITTING ||
        stage == ProvisioningStage.WAITING

    Column(
        Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState())
            .padding(16.dp)
    ) {
        Row(
            Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Column {
                Text("连接设备", style = MaterialTheme.typography.headlineSmall)
                Text(
                    deviceName,
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant
                )
            }
            TextButton(onClick = onBack) { Text("返回") }
        }

        Spacer(Modifier.height(12.dp))
        StageList(stage)

        Spacer(Modifier.height(12.dp))
        Row(
            Modifier.fillMaxWidth(),
            verticalAlignment = Alignment.CenterVertically
        ) {
            OutlinedTextField(
                value = ssid,
                onValueChange = onSsidChange,
                label = { Text("Wi-Fi 名称") },
                singleLine = true,
                enabled = !running,
                modifier = Modifier.weight(1f)
            )
            Spacer(Modifier.width(8.dp))
            Button(onClick = onScanWifi, enabled = !running && !wifiScanning) {
                Text(if (wifiScanning) "扫描中…" else "扫描")
            }
        }

        if (wifiNetworks.isNotEmpty()) {
            Spacer(Modifier.height(4.dp))
            Column(
                Modifier
                    .fillMaxWidth()
                    .background(Color(0xFFF5F5F5), RoundedCornerShape(12.dp))
                    .padding(8.dp)
            ) {
                Text(
                    "附近 WiFi（点选自动填入）",
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant
                )
                Spacer(Modifier.height(4.dp))
                wifiNetworks.take(6).forEach { net ->
                    Row(
                        Modifier
                            .fillMaxWidth()
                            .clickable(enabled = !running) { onSelectNetwork(net) }
                            .padding(vertical = 7.dp, horizontal = 4.dp),
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Text(
                            net.ssid,
                            Modifier.weight(1f),
                            color = if (net.ssid == ssid) Color(0xFF1565C0) else Color.Unspecified
                        )
                        Text(signalIcon(net.rssi), fontSize = 12.sp)
                        Spacer(Modifier.width(6.dp))
                        if (net.secured) Text("🔒", fontSize = 11.sp)
                    }
                }
            }
        }

        Spacer(Modifier.height(8.dp))
        OutlinedTextField(
            value = password,
            onValueChange = onPasswordChange,
            label = { Text("Wi-Fi 密码") },
            singleLine = true,
            enabled = !running,
            visualTransformation = PasswordVisualTransformation(),
            keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Password),
            modifier = Modifier.fillMaxWidth()
        )
        Spacer(Modifier.height(12.dp))
        Button(
            onClick = onStart,
            enabled = !running && ssid.isNotBlank(),
            modifier = Modifier.fillMaxWidth()
        ) {
            Text(if (stage == ProvisioningStage.FAILED) "重试配网" else "开始配网")
        }

        if (mtu > 0) {
            Spacer(Modifier.height(6.dp))
            Text(
                "MTU = $mtu",
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant
            )
        }

        if (stage == ProvisioningStage.SUCCESS) {
            Spacer(Modifier.height(12.dp))
            Card(
                Modifier.fillMaxWidth(),
                colors = CardDefaults.cardColors(containerColor = Color(0xFFE8F5E9))
            ) {
                Column(Modifier.padding(16.dp)) {
                    Text("配网成功", style = MaterialTheme.typography.titleMedium, color = Color(0xFF1B5E20))
                    Spacer(Modifier.height(4.dp))
                    Text("设备已联网：${ip ?: "已联网"}", color = Color(0xFF1B5E20))
                    if (deviceId != null) {
                        Spacer(Modifier.height(4.dp))
                        Text(
                            "设备 id：$deviceId　topic：iotlab/$deviceId/state",
                            style = MaterialTheme.typography.bodySmall,
                            color = Color(0xFF2E7D32)
                        )
                    }
                    Spacer(Modifier.height(4.dp))
                    Text(
                        "设备会自动连接 MQTT 并开始上报，可以返回首页了。",
                        style = MaterialTheme.typography.bodySmall,
                        color = Color(0xFF2E7D32)
                    )
                    Spacer(Modifier.height(12.dp))
                    Button(onClick = onOpenControl, enabled = deviceId != null, modifier = Modifier.fillMaxWidth()) {
                        Text("进入控制")
                    }
                }
            }
        }

        if (stage == ProvisioningStage.FAILED) {
            Spacer(Modifier.height(12.dp))
            Card(
                Modifier.fillMaxWidth(),
                colors = CardDefaults.cardColors(containerColor = Color(0xFFFFEBEE))
            ) {
                Column(Modifier.padding(16.dp)) {
                    Text("配网失败", style = MaterialTheme.typography.titleMedium, color = Color(0xFFB71C1C))
                    Spacer(Modifier.height(4.dp))
                    Text(error ?: "未知原因", color = Color(0xFFB71C1C))
                    Spacer(Modifier.height(8.dp))
                    Text(
                        "常见原因：热点不是 2.4GHz / 密码错误 / 设备已被其他手机连接。",
                        style = MaterialTheme.typography.bodySmall,
                        color = Color(0xFFC62828)
                    )
                }
            }
        }

        if (logs.isNotEmpty()) {
            Spacer(Modifier.height(16.dp))
            Text("过程日志", style = MaterialTheme.typography.titleSmall)
            Spacer(Modifier.height(4.dp))
            Column(
                Modifier
                    .fillMaxWidth()
                    .background(Color(0xFFF5F5F5))
                    .padding(8.dp)
            ) {
                logs.take(14).forEach {
                    Text(it, fontSize = 11.sp, fontFamily = FontFamily.Monospace)
                }
            }
        }
    }
}

private fun signalIcon(rssi: Int): String = when {
    rssi >= -50 -> "▂▄▆█"
    rssi >= -65 -> "▂▄▆"
    rssi >= -80 -> "▂▄"
    else -> "▂"
}

@Composable
private fun StageList(current: ProvisioningStage) {    val steps = listOf(
        ProvisioningStage.CONNECTING,
        ProvisioningStage.DISCOVERING,
        ProvisioningStage.SUBSCRIBING,
        ProvisioningStage.SENDING_SSID,
        ProvisioningStage.SENDING_PASS,
        ProvisioningStage.COMMITTING,
        ProvisioningStage.WAITING
    )
    val currentIndex = steps.indexOf(current)
    Column(Modifier.fillMaxWidth()) {
        steps.forEachIndexed { index, step ->
            val done = current == ProvisioningStage.SUCCESS || (currentIndex >= 0 && index < currentIndex)
            val active = index == currentIndex && current != ProvisioningStage.FAILED
            val color = when {
                done -> Color(0xFF2E7D32)
                active -> Color(0xFF1565C0)
                current == ProvisioningStage.FAILED && index == currentIndex -> Color(0xFFC62828)
                else -> Color(0xFF9E9E9E)
            }
            Row(
                verticalAlignment = Alignment.CenterVertically,
                modifier = Modifier.padding(vertical = 2.dp)
            ) {
                Text(
                    text = when {
                        done -> "✓"
                        active -> "●"
                        else -> "○"
                    },
                    color = color,
                    modifier = Modifier.width(20.dp)
                )
                Text(
                    step.label,
                    color = color,
                    style = if (active) MaterialTheme.typography.bodyMedium else MaterialTheme.typography.bodySmall
                )
                if (active) {
                    Spacer(Modifier.width(8.dp))
                    CircularProgressIndicator(Modifier.size(12.dp), strokeWidth = 2.dp, color = color)
                }
            }
        }
    }
}
