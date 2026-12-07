package com.example.esp32prov

import com.example.esp32prov.ble.ProvisioningProtocol
import com.example.esp32prov.control.AiProtocol
import com.example.esp32prov.control.DeviceState
import com.example.esp32prov.control.DeviceStateParser
import com.example.esp32prov.control.PendingCommands
import org.junit.Assert.*
import org.junit.Test

class ProtocolTest {
    @Test fun credentialsKeepSpacesAndOrder() {
        assertEquals(listOf("S: My WiFi ", "P: secret ", "C"),
            ProvisioningProtocol.commands(" My WiFi ", " secret "))
        assertEquals("P:***", ProvisioningProtocol.mask("P:secret"))
    }

    @Test fun unknownNotificationsCannotBecomeSuccess() {
        assertTrue(ProvisioningProtocol.parse("CONNECTED 192.168.1.2") is ProvisioningProtocol.Event.Connected)
        assertEquals(ProvisioningProtocol.Event.Unknown, ProvisioningProtocol.parse("CONNECTED_BAD"))
        assertEquals(ProvisioningProtocol.Event.Unknown, ProvisioningProtocol.parse("ID "))
    }

    @Test fun firmwareErrorsRemainSeparateFromConnectionSuccess() {
        assertTrue(ProvisioningProtocol.parse("ERR:wifi:201") is ProvisioningProtocol.Event.Error)
        assertEquals(ProvisioningProtocol.Event.Connecting, ProvisioningProtocol.parse(" CONNECTING\n"))
        assertEquals(ProvisioningProtocol.Event.DeviceId("aabbcc"), ProvisioningProtocol.parse("ID aabbcc"))
    }

    @Test fun deviceStateParserHandlesPetShadowFieldsAndBackwardCompat() {
        val payload = """
            {"online":true,"power":false,"mode":5,"bright":80,"vol":55,"rgb":"FF6B35","page":1,"face":19,"active_face":19,"temp":26.4,"humidity":52.0,"tvoc":35,"eco2":420,"aqi":1}
        """.trimIndent()
        val parsed = DeviceStateParser.parse(payload, DeviceState())!!
        assertTrue(parsed.online)
        assertFalse(parsed.power)
        assertEquals(5, parsed.mode)
        assertEquals(80, parsed.brightness)
        assertEquals(55, parsed.volume)
        assertEquals(1, parsed.page)
        assertEquals(19, parsed.face)
        assertEquals(19, parsed.activeFace)

        // Legacy payload missing power/page/face/vol preserves previous values
        val legacy = """{"online":true,"mode":2,"bright":60,"rgb":"FFFF00"}"""
        val kept = DeviceStateParser.parse(legacy, parsed)!!
        assertFalse(kept.power)
        assertEquals(55, kept.volume)
        assertEquals(1, kept.page)
        assertEquals(19, kept.face)
        assertEquals(19, kept.activeFace)
    }

    @Test fun pendingCommandsMergePetControls() {
        val pending = PendingCommands()
        assertFalse(pending.active)
        pending.setFace(16, version = 100L, now = 1000L)
        pending.setVolume(60, version = 101L, now = 1001L)
        assertTrue(pending.active)
        assertEquals(16, pending.face)
        assertEquals(60, pending.volume)
        assertEquals(0, pending.page)
        assertEquals(true, pending.power)
        pending.acknowledge(100L)
        assertTrue(pending.active)
        pending.acknowledge(101L)
        assertFalse(pending.active)
    }

    @Test fun aiProtocolEncodesAndParsesResponses() {
        val req = AiProtocol.encodeRequest("r1", "屋里闷不闷")
        assertTrue(req.contains("\"req_id\":\"r1\""))
        assertTrue(req.contains("屋里闷不闷"))

        val res = AiProtocol.parseResponse(
            """{"req_id":"r1","status":"done","reply":"温度28.5°C","actions":["切换表情：💻 写代码","💡 亮度 50%"],"model":"本地智能模式"}"""
        )!!
        assertEquals("r1", res.reqId)
        assertEquals("done", res.status)
        assertEquals("温度28.5°C", res.reply)
        assertEquals(listOf("切换表情：💻 写代码", "💡 亮度 50%"), res.actions)
        assertEquals("本地智能模式", res.model)

        val st = AiProtocol.parseGatewayStatus("""{"online":true,"mode":"local","model":"本地智能模式"}""")!!
        assertTrue(st.online)
        assertEquals("本地智能模式", st.model)
    }
}
