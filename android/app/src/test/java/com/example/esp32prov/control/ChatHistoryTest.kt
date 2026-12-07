package com.example.esp32prov.control

import org.junit.Assert.*
import org.junit.Test

class ChatHistoryTest {
    @Test fun retiredRequestsCannotReviveAfterSwitchingBackOrClearing() {
        val gate=ChatRequestGate()
        gate.retire(listOf(AiChatMessage("voice-1",false,"reply")))
        for (status in listOf("user_voice","thinking","partial","done","speech")) {
            assertFalse(gate.accepts("voice-1",status,true))
            assertFalse(gate.accepts("voice-1",status,false))
        }
        assertTrue(gate.accepts("voice-2","user_voice",false))
        assertFalse(gate.accepts("unrelated","done",false))
    }
    @Test fun restoredUnvoicedHistoryIsNotEligibleForAutomaticPlayback() {
        val restored=ChatHistory.restore(listOf(AiChatMessage("r",false,"answer"))).single()
        assertEquals("cancelled",restored.speechStatus)
    }
    @Test fun archiveRoundTripPreservesSessionsAndSelection() {
        val sessions = listOf(ChatSession("a", "第一段", 1, listOf(AiChatMessage("r-u", true, "你好"))), ChatSession("b", "新对话", 2))
        val restored = ChatHistory.decode(ChatHistory.encode(ChatBook("a", sessions)))
        assertEquals("a", restored.activeId)
        assertEquals(sessions, restored.sessions)
    }
    @Test fun restoreInterruptsPendingAndNeverRestartsSpeech() {
        val msg = AiChatMessage("r", false, "部分回复", pending=true, speechStatus="playing", requestText="问题")
        val restored = ChatHistory.restore(listOf(msg)).single()
        assertFalse(restored.pending);assertTrue(restored.isError)
        assertEquals("cancelled", restored.speechStatus)
        assertEquals("问题", restored.requestText)
    }
    @Test fun contextOnlyContainsCompleteSuccessfulPairsAndIsBounded() {
        val messages = (1..12).flatMap { n -> listOf(AiChatMessage("$n-u", true, "问$n"), AiChatMessage("$n", false, "答$n")) } +
            listOf(AiChatMessage("bad-u",true,"失败问题"),AiChatMessage("bad",false,"错误",isError=true))
        val context=ChatHistory.context(messages)
        assertEquals(20,context.size);assertEquals("问3",context.first().second)
        assertEquals("答12",context.last().second)
        assertTrue(ChatHistory.context(emptyList()).isEmpty())
    }
    @Test fun explicitEmptyContextIsEncodedForNewChat() {
        val obj=org.json.JSONObject(AiProtocol.encodeRequest("r","hello","gentle",emptyList()))
        assertEquals(0,obj.getJSONArray("context").length())
    }
    @Test fun connectionDistinguishesPhoneGatewayDeviceAndBusy() {
        assertEquals("手机连接已断开",ChatConnection.describe("DISCONNECTED",true,true,false).title)
        assertFalse(ChatConnection.describe("CONNECTED",false,true,false).canSend)
        assertEquals("电脑网关未连接",ChatConnection.describe("CONNECTED",false,true,false).title)
        assertTrue(ChatConnection.describe("CONNECTED",true,false,false).canSend)
        assertEquals("桌宠离线",ChatConnection.describe("CONNECTED",true,false,false).title)
        assertEquals("语音服务繁忙",ChatConnection.describe("CONNECTED",true,true,true).title)
    }
}
