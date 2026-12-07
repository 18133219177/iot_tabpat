package com.example.esp32prov.control

import org.junit.Assert.*
import org.junit.Test

class PendingCommandsTest {

    @Test
    fun acknowledgeWithVersionClearsPending() {
        val p = PendingCommands()
        p.setMode(4, "FF0000", version = 100L, now = 1000L)
        assertTrue(p.active)
        p.acknowledge(100L)
        assertFalse(p.active)
        assertNull(p.mode)
    }

    @Test
    fun staleVersionDoesNotClear() {
        val p = PendingCommands()
        p.setMode(4, "FF0000", version = 100L, now = 1000L)
        p.acknowledge(99L) // 小于 version，不应确认
        assertTrue(p.active)
    }

    @Test
    fun fieldLevelMergeKeepsBothPending() {
        val p = PendingCommands()
        p.setBrightness(60, version = 100L, now = 1000L)
        p.setMode(4, "FF0000", version = 101L, now = 1000L)
        // 两次操作字段级合并：mode 与 brightness 都在 pending
        assertEquals(4, p.mode)
        assertEquals(60, p.brightness)
        assertEquals("FF0000", p.rgb)
    }

    @Test
    fun expireClearsAfterDeadline() {
        val p = PendingCommands()
        p.setMode(1, null, version = 100L, now = 1000L)
        p.expire(4000L) // deadline = 1000 + 3000
        assertFalse(p.active)
    }

    @Test
    fun refreshDeadlinesExtendsDeadline() {
        val p = PendingCommands()
        p.setMode(1, null, version = 100L, now = 1000L)
        p.refreshDeadlines(5000L) // deadline = 5000 + 3000 = 8000
        p.expire(7000L)
        assertTrue(p.active)
    }
}
