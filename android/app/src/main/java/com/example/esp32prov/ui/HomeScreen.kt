package com.example.esp32prov.ui

import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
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

/**
 * 首页 · 我的设备：应用启动第一屏。
 * 已配网设备列表 + 添加设备入口；空状态给出引导。
 */
@Composable
fun HomeScreen(
    savedIds: List<String>,
    dark: Boolean,
    onOpenDevice: (String) -> Unit,
    onAddDevice: () -> Unit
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
                .padding(horizontal = 20.dp)
        ) {
            Spacer(Modifier.height(28.dp))
            Text("我的设备", color = textColor, fontSize = 26.sp, fontWeight = FontWeight.Bold)
            Spacer(Modifier.height(4.dp))
            Text(
                if (savedIds.isEmpty()) "还没有设备，先添加一台" else "共 ${savedIds.size} 台设备",
                color = dimColor, fontSize = 13.sp
            )

            Spacer(Modifier.height(22.dp))

            if (savedIds.isEmpty()) {
                // 空状态引导
                Box(
                    Modifier
                        .fillMaxWidth()
                        .background(surface, RoundedCornerShape(24.dp))
                        .border(1.dp, borderColor, RoundedCornerShape(24.dp))
                        .padding(vertical = 40.dp),
                    contentAlignment = Alignment.Center
                ) {
                    Column(horizontalAlignment = Alignment.CenterHorizontally) {
                        Text("💡", fontSize = 34.sp)
                        Spacer(Modifier.height(12.dp))
                        Text("还没有添加设备", color = textColor, fontSize = 15.sp, fontWeight = FontWeight.Medium)
                        Spacer(Modifier.height(6.dp))
                        Text(
                            "点下方「添加设备」开始配网",
                            color = dimColor, fontSize = 12.sp
                        )
                    }
                }
            } else {
                savedIds.forEach { id ->
                    Row(
                        Modifier
                            .fillMaxWidth()
                            .padding(bottom = 10.dp)
                            .background(surface, RoundedCornerShape(20.dp))
                            .border(1.dp, borderColor, RoundedCornerShape(20.dp))
                            .clickable { onOpenDevice(id) }
                            .padding(horizontal = 18.dp, vertical = 16.dp),
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Box(
                            Modifier
                                .size(40.dp)
                                .background(Color(0xFF1F4E79).copy(alpha = 0.12f), RoundedCornerShape(12.dp)),
                            contentAlignment = Alignment.Center
                        ) { Text("💡", fontSize = 18.sp) }
                        Spacer(Modifier.width(14.dp))
                        Column(Modifier.weight(1f)) {
                            Text("iotlab/$id", color = textColor, fontSize = 16.sp, fontWeight = FontWeight.Medium)
                            Spacer(Modifier.height(2.dp))
                            Text("点击进入设备概览", color = dimColor, fontSize = 11.sp)
                        }
                        Text("›", color = dimColor, fontSize = 20.sp)
                    }
                }
            }

            Spacer(Modifier.weight(1f))

            Row(
                Modifier
                    .fillMaxWidth()
                    .height(54.dp)
                    .background(Color(0xFF1F4E79), RoundedCornerShape(18.dp))
                    .clickable { onAddDevice() },
                horizontalArrangement = Arrangement.Center,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text("＋ 添加设备", color = Color.White, fontSize = 16.sp, fontWeight = FontWeight.Medium)
            }
            Spacer(Modifier.height(24.dp))
        }
    }
}
