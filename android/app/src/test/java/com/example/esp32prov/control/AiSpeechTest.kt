package com.example.esp32prov.control

import org.junit.Assert.*
import org.junit.Test

class AiSpeechTest {
    @Test fun microphoneFeedbackIgnoresLateEventsAndEncodesRetry() {
        val error = AiProtocol.parseResponse("""{"req_id":"voice-12","status":"mic","mic_status":"error","reply":"retry","retryable":true,"mic_seq":3}""")!!
        val state = AiProtocol.applyMic(null, error)!!
        assertTrue(state.retryable)
        assertEquals(state, AiProtocol.applyMic(state, error.copy(micSequence=2, micStatus="transcribing")))
        assertEquals(state, AiProtocol.applyMic(state, error.copy(reqId="voice-11", micSequence=4)))
        assertEquals(state, AiProtocol.applyMic(state, error.copy(reqId="voice-11", micStatus="receiving", micSequence=2)))
        assertEquals("voice-13", AiProtocol.applyMic(state, error.copy(reqId="voice-13",micStatus="receiving",micSequence=5))!!.reqId)
        val retry = org.json.JSONObject(AiProtocol.encodeMicRetry("r", 4294967295L))
        assertEquals(4294967295L, retry.getLong("transfer_id"))
        assertEquals("retry_mic", retry.getString("action"))
    }
    @Test fun voiceSettingsUseDedicatedRequestAndAcknowledgement() {
        val request = org.json.JSONObject(AiProtocol.encodeVoiceSetting("setting-1", "gentle"))
        assertEquals("set_voice_style", request.getString("action"))
        assertEquals("gentle", request.getString("speech_tone"))
        assertFalse(request.has("text"))
        val ack = AiProtocol.parseResponse("""{"req_id":"setting-1","status":"voice_settings","speech_tone":"gentle","ok":true}""")!!
        assertTrue(ack.settingsOk)
        assertEquals("gentle", ack.speechTone)
        assertFalse(AiProtocol.parseResponse("""{"req_id":"setting-1","status":"voice_settings","ok":false}""")!!.settingsOk)
    }
    @Test fun cancelledSpeechCannotResumeOnLateEvents() {
        val msg = AiChatMessage("r", false, "你好", speechStatus = "cancelled")
        for (status in listOf("queued", "playing", "done", "error")) {
            val res = AiProtocol.parseResponse("""{"req_id":"r","status":"speech","speech_status":"$status"}""")!!
            assertEquals(msg, AiProtocol.applySpeech(msg, res))
        }
        val request = org.json.JSONObject(AiProtocol.encodeStopSpeech("r"))
        assertEquals("r", request.getString("req_id"))
        assertEquals("stop_speech", request.getString("action"))
    }
    @Test fun requestCarriesManualToneAndDefaultsToCalm() {
        for (tone in listOf("calm", "happy", "gentle")) {
            val request = org.json.JSONObject(AiProtocol.encodeRequest("r1", "你好", tone))
            assertEquals(tone, request.getString("speech_tone"))
            assertEquals("你好", request.getString("text"))
        }
        assertEquals("calm", org.json.JSONObject(AiProtocol.encodeRequest("r1", "你好")).getString("speech_tone"))
        assertEquals("calm", org.json.JSONObject(AiProtocol.encodeRequest("r1", "你好", "auto")).getString("speech_tone"))
    }

    @Test fun completedSpeechCannotRegressOnDelayedProgress() {
        val reply = AiChatMessage("r1", false, "你好", speechStatus = "done", speechDetail = "桌宠已播报")
        val delayed = AiProtocol.parseResponse("""{"req_id":"r1","status":"speech","speech_status":"playing"}""")!!
        assertEquals(reply, AiProtocol.applySpeech(reply, delayed))
    }

    @Test fun repeatedTextReplyPreservesSpeechCompletion() {
        val reply = AiChatMessage("r1", false, "你好", speechStatus = "done", speechDetail = "桌宠已播报")
        val repeated = AiProtocol.parseResponse("""{"req_id":"r1","status":"done","reply":"你好"}""")!!
        assertEquals("done", AiProtocol.applyReply(reply, repeated).speechStatus)
    }

    @Test fun speechProgressPreservesExistingReplyAndActions() {
        val reply = AiChatMessage("r1", false, "你好", listOf("摸头"))
        val response = AiProtocol.parseResponse("""{"req_id":"r1","status":"speech","speech_status":"done","speech_detail":"桌宠已播报"}""")!!
        val updated = AiProtocol.applySpeech(reply, response)
        assertEquals("你好", updated.text)
        assertEquals(listOf("摸头"), updated.actions)
        assertEquals("done", updated.speechStatus)
        assertEquals("桌宠已播报", updated.speechDetail)
        assertFalse(updated.isError)
    }

    @Test fun unrelatedSpeechCannotUpdateAnotherMessage() {
        val reply = AiChatMessage("r1", false, "你好")
        val response = AiProtocol.parseResponse("""{"req_id":"r2","status":"speech","speech_status":"error"}""")!!
        assertEquals(reply, AiProtocol.applySpeech(reply, response))
    }
}
