package com.example.esp32prov.ui

import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

/** 设备设置页：设备信息 + 固件升级（OTA）。从概览页进入。 */
@Composable
fun SettingsScreen(
    deviceId: String,
    online: Boolean,
    mqttConnected: Boolean,
    firmware: String,
    otaProgress: Int,
    dark: Boolean,
    onUpgrade: () -> Unit,
    onBack: () -> Unit
) {
    val palette = if (dark) NightPalette else DayPalette
    val bg by animateColorAsState(palette.bg, tween(420), label = "bg")
    val surface by animateColorAsState(palette.surface, tween(420), label = "surface")
    val textColor by animateColorAsState(palette.text, tween(420), label = "text")
    val dimColor by animateColorAsState(palette.dim, tween(420), label = "dim")
    val borderColor by animateColorAsState(palette.chipBorder, tween(420), label = "border")

    MaterialTheme(colorScheme = if (dark) darkColorScheme() else lightColorScheme()) {
        Column(
            Modifier
                .fillMaxSize()
                .background(bg)
        ) {
            Row(
                Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 16.dp, vertical = 8.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                TextButton(onClick = onBack) { Text("‹ 返回", color = dimColor, fontSize = 15.sp) }
                Spacer(Modifier.weight(1f))
                Text("设备设置", color = textColor, fontSize = 17.sp, fontWeight = FontWeight.Medium)
                Spacer(Modifier.weight(1f))
                Spacer(Modifier.width(56.dp))
            }

            Column(
                Modifier
                    .fillMaxSize()
                    .padding(horizontal = 20.dp)
            ) {
                Spacer(Modifier.height(8.dp))

                // 设备信息
                Column(
                    Modifier
                        .fillMaxWidth()
                        .background(surface, RoundedCornerShape(24.dp))
                        .border(1.dp, borderColor, RoundedCornerShape(24.dp))
                        .padding(18.dp)
                ) {
                    Text("设备信息", color = dimColor, fontSize = 12.sp)
                    Spacer(Modifier.height(12.dp))
                    InfoRow("设备 ID", "iotlab/$deviceId", textColor, dimColor)
                    InfoRow("固件版本", firmware.ifBlank { "--" }, textColor, dimColor)
                    InfoRow("连接状态", if (online) "在线" else "离线", textColor, dimColor)
                    InfoRow("MQTT", if (mqttConnected) "已连接" else "未连接", textColor, dimColor)
                }

                Spacer(Modifier.height(18.dp))

                // 固件升级
                Column(
                    Modifier
                        .fillMaxWidth()
                        .background(surface, RoundedCornerShape(24.dp))
                        .border(1.dp, borderColor, RoundedCornerShape(24.dp))
                        .padding(18.dp)
                ) {
                    Text("固件升级", color = dimColor, fontSize = 12.sp)
                    Spacer(Modifier.height(8.dp))
                    Text(
                        if (otaProgress >= 0) "正在升级：$otaProgress%" else "通过 OTA 升级到最新固件（A/B 分区 + 签名校验）",
                        color = textColor, fontSize = 13.sp
                    )
                    Spacer(Modifier.height(14.dp))
                    Row(
                        Modifier
                            .fillMaxWidth()
                            .height(46.dp)
                            .background(
                                if (otaProgress >= 0) dimColor.copy(alpha = 0.25f) else Color(0xFF1F4E79),
                                RoundedCornerShape(14.dp)
                            )
                            .clickable(enabled = otaProgress < 0 && online) { onUpgrade() },
                        horizontalArrangement = Arrangement.Center,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Text(
                            if (otaProgress >= 0) "升级中…" else "检查并升级固件",
                            color = Color.White, fontSize = 15.sp, fontWeight = FontWeight.Medium
                        )
                    }
                    if (!online) {
                        Spacer(Modifier.height(8.dp))
                        Text("设备离线时无法升级", color = dimColor, fontSize = 11.sp)
                    }
                }
            }
        }
    }
}

@Composable
private fun InfoRow(label: String, value: String, textColor: Color, dimColor: Color) {
    Row(
        Modifier.fillMaxWidth().padding(vertical = 5.dp),
        horizontalArrangement = Arrangement.SpaceBetween
    ) {
        Text(label, color = dimColor, fontSize = 13.sp)
        Text(value, color = textColor, fontSize = 13.sp)
    }
}
