package com.example.esp32prov.mqtt

import android.os.Handler
import android.os.Looper
import org.eclipse.paho.client.mqttv3.*
import org.eclipse.paho.client.mqttv3.persist.MemoryPersistence
import org.json.JSONObject
import java.util.UUID
import java.util.concurrent.Executors

/** Main-thread API, asynchronous Paho operations, bounded background resource cleanup. */
class MqttManager(
    private val broker: String = "ssl://broker.example.com:8883",
    private val onPayload: (String) -> Unit,
    private val onStatus: (Status) -> Unit,
    private val onAiResponse: (String) -> Unit = {},
    private val onAiStatus: (String) -> Unit = {}
) {
    enum class Status { CONNECTING, CONNECTED, RECONNECTED, DISCONNECTED, ERROR }

    private data class Session(val id: String, val client: MqttAsyncClient)
    private val mainHandler = Handler(Looper.getMainLooper())
    private val cleanup = Executors.newSingleThreadExecutor()
    private var session: Session? = null
    private var closed = false

    fun connect(deviceId: String) {
        if (closed) return
        disconnect()
        val c = try {
            MqttAsyncClient(broker, "esp32prov-${UUID.randomUUID()}", MemoryPersistence())
        } catch (e: Exception) { onStatus(Status.ERROR); return }
        val current = Session(deviceId, c)
        session = current
        c.setCallback(object : MqttCallbackExtended {
            override fun connectComplete(reconnect: Boolean, serverURI: String?) = dispatch(current) {
                try {
                    val topics = arrayOf("iotlab/$deviceId/state", "iotlab/$deviceId/ai/res", "iotlab/ai/status")
                    val qos = intArrayOf(1, 1, 1)
                    c.subscribe(topics, qos, null, listener(current) {
                        onStatus(if (reconnect) Status.RECONNECTED else Status.CONNECTED)
                    })
                } catch (e: Exception) { onStatus(Status.ERROR) }
            }
            override fun connectionLost(cause: Throwable?) = dispatch(current) { onStatus(Status.DISCONNECTED) }
            override fun messageArrived(topic: String?, message: MqttMessage?) {
                val payload = message?.payload?.toString(Charsets.UTF_8) ?: return
                when (topic) {
                    "iotlab/$deviceId/state" -> dispatch(current) { onPayload(payload) }
                    "iotlab/$deviceId/ai/res" -> dispatch(current) { onAiResponse(payload) }
                    "iotlab/ai/status" -> dispatch(current) { onAiStatus(payload) }
                }
            }
            override fun deliveryComplete(token: IMqttDeliveryToken?) = Unit
        })
        onStatus(Status.CONNECTING)
        val options = MqttConnectOptions().apply {
            isAutomaticReconnect = true
            isCleanSession = true
            keepAliveInterval = 30
            connectionTimeout = 10
            userName = "YOUR_MQTT_USERNAME"
            password = "YOUR_MQTT_PASSWORD".toCharArray()
        }
        try { c.connect(options, null, listener(current) {}) }
        catch (e: Exception) { onStatus(Status.ERROR) }
    }

    /** QoS 1 acknowledges broker delivery; device execution is confirmed by telemetry. */
    fun sendCommand(command: String) {
        val current = session ?: return
        if (!current.client.isConnected) { onStatus(Status.ERROR); return }
        try {
            current.client.publish("iotlab/${current.id}/cmd",
                command.toByteArray(Charsets.UTF_8),
                1,
                false,
                null,
                listener(current) {})
        } catch (e: Exception) { onStatus(Status.ERROR) }
    }

    /** 触发 OTA：向 iotlab/<id>/ota 发布 {url,sig} JSON */
    fun sendOta(url: String, sig: String) {
        val current = session ?: return
        if (!current.client.isConnected) { onStatus(Status.ERROR); return }
        try {
            val json = JSONObject().put("url", url).put("sig", sig).toString()
            current.client.publish("iotlab/${current.id}/ota",
                json.toByteArray(Charsets.UTF_8),
                1,
                false,
                null,
                listener(current) {})
        } catch (e: Exception) { onStatus(Status.ERROR) }
    }

    /** 发送自然语言对话请求给 AI 网关（iotlab/<id>/ai/req） */
    fun sendAiRequest(json: String) {
        val current = session ?: return
        if (!current.client.isConnected) { onStatus(Status.ERROR); return }
        try {
            current.client.publish("iotlab/${current.id}/ai/req",
                json.toByteArray(Charsets.UTF_8),
                1,
                false,
                null,
                listener(current) {})
        } catch (e: Exception) { onStatus(Status.ERROR) }
    }

    /** 发布期望状态到 desired（retain=true）：设备离线时 broker 暂存，上线自动收到 */
    fun sendDesired(json: String) {
        val current = session ?: return
        if (!current.client.isConnected) { onStatus(Status.ERROR); return }
        try {
            current.client.publish("iotlab/${current.id}/desired",
                json.toByteArray(Charsets.UTF_8),
                1,
                true,
                null,
                listener(current) {})
        } catch (e: Exception) { onStatus(Status.ERROR) }
    }

    fun disconnect() {
        val previous = session
        session = null // Invalidate callbacks before any asynchronous resource cleanup.
        previous?.let {
            cleanup.execute {
                try { it.client.disconnectForcibly(0, 1000, false) }
                catch (_: Exception) { /* Also close a connecting or disconnected client. */ }
                finally { runCatching { it.client.close(true) } }
            }
        }
    }

    fun close() {
        if (closed) return
        disconnect()
        closed = true
        mainHandler.removeCallbacksAndMessages(null)
        cleanup.shutdown()
    }

    private fun dispatch(current: Session, action: () -> Unit) {
        mainHandler.post { if (!closed && session === current) action() }
    }

    private fun listener(current: Session, success: () -> Unit) = object : IMqttActionListener {
        override fun onSuccess(token: IMqttToken?) = dispatch(current, success)
        override fun onFailure(token: IMqttToken?, error: Throwable?) = dispatch(current) { onStatus(Status.ERROR) }
    }
}
