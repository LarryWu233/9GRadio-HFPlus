package com.radiosport.ninegradio.source

import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager
import com.radiosport.ninegradio.debug.DebugBus
import com.radiosport.ninegradio.pipeline.CaptureClock
import com.radiosport.ninegradio.pipeline.IqStream
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow

enum class Rsp1FrontEnd {
    ORIGINAL, GENERIC;

    companion object {
        const val PREFERENCE = "device_rsp1_frontend"
        fun fromPreference(value: String?) = entries.firstOrNull { it.name == value } ?: ORIGINAL
    }
}

class Rsp1Source(
    private val usbManager: UsbManager,
    val usbDevice: UsbDevice,
    private val frontEnd: Rsp1FrontEnd
) : IqSource {
    companion object {
        const val NAME = "SDRplay RSP1"
        fun matches(vendor: Int, product: Int) = vendor == 0x1df7 && product == 0x2500
        fun isSupported(device: UsbDevice) = matches(device.vendorId, device.productId)
    }

    private external fun nativeOpen(fd: Int, generic: Boolean): Long
    private external fun nativeClose(handle: Long)
    private external fun nativeStart(handle: Long): Boolean
    private external fun nativeStop(handle: Long)
    private external fun nativeRunning(handle: Long): Boolean
    private external fun nativeRate(handle: Long, rate: Int): Boolean
    private external fun nativeTune(handle: Long, hz: Long): Boolean
    private external fun nativeGain(handle: Long, gain: Int): Boolean

    override val capabilities = DeviceCapabilities.RSP1
    private val samples = IqStream()
    private val clock = CaptureClock()
    override val iqFlow = samples.flow
    override val iqSubscriberCount get() = samples.subscriberCount
    private val status = MutableStateFlow(IqSource.SourceStatus(
        centerFreqHz = capabilities.defaultFrequencyHz,
        sampleRate = capabilities.defaultRate,
        gainDb10 = capabilities.defaultGainIndex * 10,
        gainMode = 1,
        tunerAgcEnabled = false,
        hardwareAgcEnabled = false
    ))
    override val statusFlow = status.asStateFlow()
    @Volatile private var handle = 0L
    @Volatile private var lastIqNanos = 0L
    private var streaming = false

    // The native reader publishes a fresh array and the frequency actually applied by its worker.
    @Suppress("unused")
    private fun onIq(iq: FloatArray, frequency: Long, lost: Long) {
        lastIqNanos = System.nanoTime()
        val meta = clock.stamp(iq.size / 2, status.value.sampleRate, frequency,
            arrivalNanos = lastIqNanos, driverLostSamples = lost)
        samples.offer(IqBlock.Float32(iq, meta.sequence, meta))
        DebugBus.recordIqTransfer(iq.size * 2, iq.size * 2, 0L)
        DebugBus.tick(DebugBus.STAGE_IQ_STREAM)
    }

    @Synchronized override fun open(): Boolean {
        if (handle != 0L) return true
        if (runCatching { System.loadLibrary("ninegradio_rsp1") }.isFailure)
            return fail("RSP1 驱动未能加载")
        val connection = usbManager.openDevice(usbDevice) ?: return fail("无法打开 RSP1 USB 连接")
        handle = try {
            nativeOpen(connection.fileDescriptor, frontEnd == Rsp1FrontEnd.GENERIC)
        } finally {
            // The driver retains its own duplicate of this already authorized descriptor.
            connection.close()
        }
        if (handle == 0L) return fail("RSP1 初始化失败，请检查 USB 连接与前端配置")
        if (!nativeRate(handle, capabilities.defaultRate) ||
            !nativeTune(handle, capabilities.defaultFrequencyHz) ||
            !nativeGain(handle, capabilities.defaultGainIndex)) {
            close()
            return fail("RSP1 未接受初始调谐参数")
        }
        status.value = status.value.copy(connected = true, streamRestartRequired = false, error = null)
        return true
    }

    @Synchronized override fun startStreaming(bufferSize: Int) {
        if (handle == 0L || streaming) return
        clock.restart()
        lastIqNanos = System.nanoTime()
        streaming = nativeStart(handle)
        if (!streaming) {
            nativeStop(handle)
            fail("RSP1 无法启动 IQ 数据流")
        }
    }

    @Synchronized override fun pollStreamingStatus() {
        if (!streaming || status.value.streamRestartRequired || handle == 0L) return
        when {
            usbManager.deviceList[usbDevice.deviceName] == null -> fail("RSP1 USB 已断开")
            !nativeRunning(handle) -> fail("RSP1 IQ 数据流已停止，请重新打开设备")
            System.nanoTime() - lastIqNanos > 3_000_000_000L -> fail("RSP1 超过 3 秒未收到 IQ 数据")
        }
    }

    @Synchronized override fun stopStreaming() {
        if (streaming && handle != 0L) nativeStop(handle)
        streaming = false
    }

    @Synchronized override fun close() {
        stopStreaming()
        if (handle != 0L) nativeClose(handle)
        handle = 0L
        status.value = status.value.copy(connected = false)
        samples.complete()
    }

    @Synchronized override fun setCenterFrequency(freqHz: Long): Boolean {
        if (handle == 0L || !capabilities.supportsFrequency(freqHz)) return false
        if (status.value.streamRestartRequired) return false
        if (freqHz == getCenterFrequency()) return true
        if (!nativeTune(handle, freqHz)) return fail("RSP1 调谐失败，请重新打开设备")
        status.value = status.value.copy(centerFreqHz = freqHz)
        return true
    }

    override fun getCenterFrequency() = status.value.centerFreqHz

    @Synchronized override fun setSampleRate(rateHz: Int): Boolean {
        if (handle == 0L || rateHz !in capabilities.sampleRates || status.value.streamRestartRequired) return false
        if (rateHz == getSampleRate()) return true
        val resume = streaming
        stopStreaming()
        if (!nativeRate(handle, rateHz)) return fail("RSP1 采样率设置失败，请重新打开设备")
        status.value = status.value.copy(sampleRate = rateHz)
        if (resume) startStreaming()
        return !status.value.streamRestartRequired
    }

    override fun getSampleRate() = status.value.sampleRate

    @Synchronized override fun setGain(gainIndex: Int) {
        val index = gainIndex.coerceIn(0, getGainCount() - 1)
        if (handle == 0L || status.value.streamRestartRequired || getGainIndex() == index) return
        if (nativeGain(handle, index)) {
            status.value = status.value.copy(gainDb10 = index * 10)
        } else fail("RSP1 增益设置失败，请重新打开设备")
    }

    override fun getGainIndex() = status.value.gainDb10 / 10
    override fun getGainDb() = status.value.gainDb10 / 10f
    override fun getGainCount() = 103
    override fun setGainMode(mode: Int) = Unit
    override fun setTunerAgcEnabled(enable: Boolean) = Unit
    override fun setHardwareAgcEnabled(enable: Boolean) = Unit
    override fun setBiasTee(enable: Boolean) = Unit
    override fun setDirectSampling(mode: Int) = Unit
    override fun getDirectSampling() = 0
    override fun setPpmCorrection(ppm: Int) = Unit
    override fun getPpmCorrection() = 0
    override fun getSourceName() = if (frontEnd == Rsp1FrontEnd.ORIGINAL) NAME else "RSP1（通用克隆）"
    override fun isOpen() = handle != 0L

    private fun fail(message: String): Boolean {
        status.value = status.value.copy(error = message, streamRestartRequired = true)
        return false
    }
}
