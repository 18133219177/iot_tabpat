package com.example.esp32prov.ui

import androidx.compose.ui.graphics.Color

/**
 * 界面配色。日间/夜间各一套，控制页所有颜色都从这里取，
 * 切换主题时整页一起变，不用到处 if (dark)。
 */
data class Palette(
    val bg: Color,
    val surface: Color,
    val surface2: Color,
    val text: Color,
    val dim: Color,
    val chipBg: Color,
    val chipBorder: Color,
    val heroEdge: Color,
    val navBar: Int
)

val NightPalette = Palette(
    bg = Color(0xFF0E0F12),
    surface = Color(0xFF17181D),
    surface2 = Color(0xFF22242B),
    text = Color(0xFFFFFFFF),
    dim = Color(0xFF9BA1AB),
    chipBg = Color(0xFF17181D),
    chipBorder = Color(0x1FFFFFFF),
    heroEdge = Color(0xFF111318),
    navBar = 0xFF0E0F12.toInt()
)

val DayPalette = Palette(
    bg = Color(0xFFF4F5F7),
    surface = Color(0xFFFFFFFF),
    surface2 = Color(0xFFECEFF3),
    text = Color(0xFF16181D),
    dim = Color(0xFF6B7280),
    chipBg = Color(0xFFFFFFFF),
    chipBorder = Color(0x14000000),
    heroEdge = Color(0xFFE9ECF1),
    navBar = 0xFFF4F5F7.toInt()
)
