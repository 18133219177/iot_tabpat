package com.example.esp32prov.ui

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderDefaults
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.rememberModalBottomSheetState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlin.math.atan2
import kotlin.math.hypot

/**
 * 自定义取色弹层：色轮 + RGB 滑杆 + 实时预览。
 *
 * 色轮用 sweepGradient 画 360 段色相，中间挖空显示当前颜色；
 * 手指在环上拖动时按角度算色相（0~360）。
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun CustomColorSheet(
    initialHex: String,
    palette: Palette,
    onDismiss: () -> Unit,
    onApply: (String) -> Unit
) {
    val sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true)
    val haptics = androidx.compose.ui.platform.LocalHapticFeedback.current
    var color by remember(initialHex) { mutableStateOf(parseHexColor(initialHex) ?: Color(0xFFFF3B30)) }
    var hue by remember(initialHex) { mutableStateOf(colorToHue(color)) }

    ModalBottomSheet(
        onDismissRequest = onDismiss,
        sheetState = sheetState,
        containerColor = palette.surface
    ) {
        Column(Modifier.padding(horizontal = 24.dp).padding(bottom = 28.dp)) {
            Text("自定义颜色", fontSize = 18.sp, fontWeight = FontWeight.SemiBold, color = palette.text)
            Spacer(Modifier.height(16.dp))

            // ---- 色轮 ----
            Box(
                Modifier
                    .fillMaxWidth()
                    .height(260.dp),
                contentAlignment = Alignment.Center
            ) {
                ColorWheel(
                    hue = hue,
                    centerColor = color,
                    palette = palette,
                    onHueChange = {
                        hue = it
                        color = Color.hsv(it, 1f, 1f)
                    },
                    modifier = Modifier.size(240.dp)
                )
            }

            Spacer(Modifier.height(8.dp))
            Row(verticalAlignment = Alignment.CenterVertically) {
                Box(
                    Modifier
                        .size(36.dp)
                        .clip(CircleShape)
                        .background(color)
                        .border(1.dp, palette.chipBorder, CircleShape)
                )
                Spacer(Modifier.width(12.dp))
                Text(
                    "#" + color.toHex(),
                    fontSize = 15.sp,
                    fontFamily = FontFamily.Monospace,
                    color = palette.text
                )
            }

            Spacer(Modifier.height(12.dp))
            RgbSlider("R", color.red, Color(0xFFE53935), palette) {
                color = Color(it, color.green, color.blue)
            }
            RgbSlider("G", color.green, Color(0xFF43A047), palette) {
                color = Color(color.red, it, color.blue)
            }
            RgbSlider("B", color.blue, Color(0xFF1E88E5), palette) {
                color = Color(color.red, color.green, it)
            }

            Spacer(Modifier.height(16.dp))
            Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                TextButton(onClick = onDismiss, modifier = Modifier.weight(1f)) {
                    Text("取消", color = palette.dim)
                }
                Button(
                    onClick = {
                        haptics.performHapticFeedback(androidx.compose.ui.hapticfeedback.HapticFeedbackType.LongPress)
                        onApply("#" + color.toHex())
                    },
                    modifier = Modifier.weight(2f),
                    colors = ButtonDefaults.buttonColors(containerColor = Color(0xFFB388FF))
                ) {
                    Text("应用")
                }
            }
        }
    }
}

@Composable
private fun ColorWheel(
    hue: Float,
    centerColor: Color,
    palette: Palette,
    onHueChange: (Float) -> Unit,
    modifier: Modifier = Modifier
) {
    Canvas(
        modifier = modifier
            .pointerInput(Unit) {
                detectTapGestures { offset -> onHue(offset, size.width, size.height, onHueChange) }
            }
            .pointerInput(Unit) {
                detectDragGestures { change, _ ->
                    onHue(change.position, size.width, size.height, onHueChange)
                }
            }
    ) {
        val radius = size.minDimension / 2f
        val colors = List(361) { i -> Color.hsv(i.toFloat(), 1f, 1f) }
        drawCircle(
            brush = Brush.sweepGradient(colors),
            radius = radius
        )
        // 中间挖空，露出一半的当前色作为预览底
        drawCircle(color = palette.surface, radius = radius * 0.62f)
        drawCircle(color = centerColor.copy(alpha = 0.85f), radius = radius * 0.60f)

        // 当前色相指示点
        val rad = Math.toRadians(hue.toDouble())
        val x = center.x + (radius * 0.81f) * kotlin.math.cos(rad).toFloat()
        val y = center.y + (radius * 0.81f) * kotlin.math.sin(rad).toFloat()
        drawCircle(color = Color.White, radius = 10f, center = Offset(x, y))
        drawCircle(color = Color.Black.copy(alpha = 0.25f), radius = 12f, center = Offset(x, y), style = androidx.compose.ui.graphics.drawscope.Stroke(width = 2f))
    }
}

private fun onHue(offset: Offset, w: Int, h: Int, onHueChange: (Float) -> Unit) {
    val cx = w / 2f
    val cy = h / 2f
    val dx = offset.x - cx
    val dy = offset.y - cy
    if (hypot(dx, dy) < (w / 2f) * 0.55f) return   // 中心区域不响应，避免误触
    var angle = Math.toDegrees(atan2(dy.toDouble(), dx.toDouble())).toFloat()
    if (angle < 0) angle += 360f
    onHueChange(angle)
}

@Composable
private fun RgbSlider(
    label: String,
    value: Float,
    tint: Color,
    palette: Palette,
    onChange: (Float) -> Unit
) {
    Row(verticalAlignment = Alignment.CenterVertically) {
        Text(label, fontSize = 12.sp, color = tint, modifier = Modifier.width(14.dp))
        Slider(
            value = value * 255f,
            onValueChange = { onChange(it / 255f) },
            valueRange = 0f..255f,
            colors = SliderDefaults.colors(
                thumbColor = tint,
                activeTrackColor = tint,
                inactiveTrackColor = palette.surface2
            ),
            modifier = Modifier.weight(1f).padding(horizontal = 8.dp)
        )
        Text(
            "${(value * 255).toInt()}",
            fontSize = 11.sp,
            fontFamily = FontFamily.Monospace,
            color = palette.dim,
            modifier = Modifier.width(32.dp)
        )
    }
}

// ---------------- 颜色工具 ----------------

private fun Color.toHex(): String = String.format(
    java.util.Locale.US, "%02X%02X%02X",
    (red * 255).toInt().coerceIn(0, 255),
    (green * 255).toInt().coerceIn(0, 255),
    (blue * 255).toInt().coerceIn(0, 255)
)

private fun colorToHue(c: Color): Float {
    val hsv = FloatArray(3)
    android.graphics.Color.RGBToHSV(
        (c.red * 255).toInt().coerceIn(0, 255),
        (c.green * 255).toInt().coerceIn(0, 255),
        (c.blue * 255).toInt().coerceIn(0, 255),
        hsv
    )
    return hsv[0]
}

/** "#RRGGBB" 或 "RRGGBB" → Color */
fun parseHexColor(hex: String): Color? {
    val clean = hex.removePrefix("#")
    if (clean.length != 6) return null
    return runCatching {
        Color(
            clean.substring(0, 2).toInt(16),
            clean.substring(2, 4).toInt(16),
            clean.substring(4, 6).toInt(16)
        )
    }.getOrNull()
}
