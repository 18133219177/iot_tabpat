package com.example.esp32prov.control

/**
 * 待确认的"期望状态"：用户每次操作只改一个字段，pending 维护合并后的完整期望。
 * desired 是整体快照（带整体 version），设备回报的 appliedVersion 追平即全部确认——
 * 因此用单一 version + 单一 deadline，不再按字段拆分。
 */
class PendingCommands {
    var power: Boolean? = null
        private set
    var mode: Int? = null
        private set
    var brightness: Int? = null
        private set
    var volume: Int? = null
        private set
    var rgb: String? = null
        private set
    var page: Int? = null
        private set
    var face: Int? = null
        private set
    private var version = 0L
    private var deadline = 0L

    fun setPower(value: Boolean, version: Long, now: Long) {
        power = value
        this.version = version
        deadline = now + 3000
    }

    fun setMode(value: Int, color: String?, version: Long, now: Long) {
        mode = value
        rgb = color
        this.version = version
        deadline = now + 3000
    }

    fun setBrightness(value: Int, version: Long, now: Long) {
        brightness = value
        this.version = version
        deadline = now + 3000
    }

    fun setVolume(value: Int, version: Long, now: Long) {
        volume = value
        this.version = version
        deadline = now + 3000
    }

    fun setPage(value: Int, version: Long, now: Long) {
        page = value
        power = true
        this.version = version
        deadline = now + 3000
    }

    fun setFace(value: Int, version: Long, now: Long) {
        face = value
        page = 0
        power = true
        this.version = version
        deadline = now + 3000
    }

    /** 设备回报的 appliedVersion 追平即确认（desired 是整体快照，整体确认） */
    fun acknowledge(appliedVersion: Long) {
        if (appliedVersion >= version) clear()
    }

    fun expire(now: Long) {
        if (now >= deadline) clear()
    }

    /** 设备刚从离线恢复：重新计时，给设备时间确认（避免离线期间的 pending 立刻过期） */
    fun refreshDeadlines(now: Long) {
        deadline = now + 3000
    }

    fun clear() {
        power = null
        mode = null
        brightness = null
        volume = null
        rgb = null
        page = null
        face = null
    }

    val active: Boolean
        get() = power != null || mode != null || brightness != null || volume != null || page != null || face != null
}
