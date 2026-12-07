package com.example.esp32prov.control

import org.junit.Assert.*
import org.junit.Test

class DeviceStateParserTest {

    @Test
    fun parseFullState() {
        val prev = DeviceState()
        val s = DeviceStateParser.parse(
            """{"online":true,"mode":4,"bright":68,"rgb":"2FD3D3","rssi":-30,"uptime":100,"firmware":"1.3.0","version":123456789,"time":1795619098}""",
            prev
        )
        assertNotNull(s)
        assertEquals(true, s!!.online)
        assertEquals(4, s.mode)
        assertEquals(68, s.brightness)
        assertEquals("2FD3D3", s.rgb)
        assertEquals(123456789L, s.version)
        assertEquals(1795619098L, s.time)
    }

    @Test
    fun missingVersionKeepsPrevious() {
        val prev = DeviceState(version = 555L)
        val s = DeviceStateParser.parse(
            """{"online":true,"mode":1,"bright":50,"rgb":"FF0000","rssi":-20,"firmware":"1.3.0"}""",
            prev
        )
        assertEquals(555L, s!!.version) // 缺 version 保旧值
    }

    @Test
    fun offlineKeepsLastKnownState() {
        val prev = DeviceState(mode = 4, brightness = 68, rgb = "2FD3D3", version = 100L)
        val s = DeviceStateParser.parse("""{"online":false}""", prev)
        assertEquals(false, s!!.online)
        assertEquals(4, s.mode) // LWT 只改 online，其余保旧值
        assertEquals(100L, s.version)
    }
}
