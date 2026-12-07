package com.example.esp32prov.control

import org.junit.Assert.*
import org.junit.Test

class MemoryProtocolTest {
    @Test fun conflictKeepsOldFactAndRevisionForExplicitUpdate() {
        val raw="""{"req_id":"r","status":"memory","ok":false,"reply":"请选择旧记忆","memories":[],"conflicts":[{"id":9,"text":"我喜欢蓝色","revision":4,"updated_at":123}]}"""
        val response=MemoryProtocol.parseResponse(raw)!!
        assertFalse(response.ok)
        assertEquals(9L,response.conflicts.single().id)
        assertEquals(4,response.conflicts.single().revision)
    }
    @Test fun supportsThreeHundredUnicodeCodePoints() {
        val text="😀".repeat(300)
        val row=org.json.JSONObject().put("id",1).put("text",text).put("revision",1).put("updated_at",1)
        val response=org.json.JSONObject().put("req_id","r").put("status","memory").put("ok",true)
            .put("memories",org.json.JSONArray().put(row))
        assertEquals(text,MemoryProtocol.parseResponse(response.toString())!!.items.single().text)
        row.put("text",text+"a")
        assertNull(MemoryProtocol.parseResponse(response.toString()))
    }
    @Test fun editIncludesVersionAndExactText() {
        val json=org.json.JSONObject(MemoryProtocol.request("r","update","我喜欢蓝色",7,2))
        assertEquals("memory_update",json.getString("action"))
        assertEquals(7,json.getLong("memory_id"));assertEquals(2,json.getInt("revision"))
        assertEquals("我喜欢蓝色",json.getString("text"))
    }
    @Test fun parsesMemoryListWithoutMixingChatMessages() {
        val reply=MemoryProtocol.parseResponse("""{"req_id":"r","status":"memory","ok":true,"reply":"已读取","memories":[{"id":7,"text":"我喜欢蓝色","revision":2,"updated_at":123}]}""")!!
        assertTrue(reply.ok);assertEquals("我喜欢蓝色",reply.items.single().text)
        assertNull(MemoryProtocol.parseResponse("""{"req_id":"r","status":"done","reply":"hello"}"""))
    }
}
