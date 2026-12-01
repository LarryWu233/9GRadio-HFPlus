package com.radiosport.ninegradio

import com.radiosport.ninegradio.dsp.DemodMode
import com.radiosport.ninegradio.pipeline.IqSampleFormat
import com.radiosport.ninegradio.source.DeviceCapabilities
import com.radiosport.ninegradio.source.Rsp1FrontEnd
import com.radiosport.ninegradio.source.Rsp1Source
import org.junit.Assert.*
import org.junit.Test

class Rsp1CapabilitiesTest {
    @Test fun sharedUsbIdAndExplicitFrontEnd() {
        assertTrue(Rsp1Source.matches(0x1df7, 0x2500))
        assertFalse(Rsp1Source.matches(0x1df7, 0x3000))
        assertFalse(Rsp1Source.matches(0x0bda, 0x2838))
        assertEquals(Rsp1FrontEnd.ORIGINAL, Rsp1FrontEnd.fromPreference(null))
        assertEquals(Rsp1FrontEnd.ORIGINAL, Rsp1FrontEnd.fromPreference("invalid"))
        assertEquals(Rsp1FrontEnd.GENERIC, Rsp1FrontEnd.fromPreference("GENERIC"))
    }

    @Test fun limitsAndModuleRoutingUseTheNewReceiverProfile() {
        val rsp1 = DeviceCapabilities.RSP1
        assertEquals(10_000_000L, rsp1.defaultFrequencyHz)
        assertEquals(DemodMode.AM, rsp1.defaultMode)
        assertEquals(listOf(2_000_000, 2_400_000), rsp1.sampleRates)
        assertEquals(1_536_000, rsp1.maxChannelBandwidth(rsp1.defaultRate))
        assertFalse(rsp1.supportsFrequency(9_999))
        assertTrue(rsp1.supportsFrequency(10_000))
        assertTrue(rsp1.supportsFrequency(2_000_000_000))
        assertFalse(rsp1.supportsFrequency(2_000_000_001))
        assertEquals(listOf(10_000L..1_000_000L), rsp1.scanRanges(500, 1_000_000))
        assertEquals(setOf(IqSampleFormat.FLOAT_32), rsp1.moduleSupport().formats)
        assertTrue(rsp1.supportsMode(DemodMode.AM))
        assertTrue(rsp1.supportsMode(DemodMode.WFM))
        assertTrue(rsp1.supportsMode(DemodMode.AIS))
        assertFalse(rsp1.supportsMode(DemodMode.ADSB))
        assertTrue(DeviceCapabilities.RTL.supportsMode(DemodMode.ADSB))
        assertFalse(rsp1.biasTee || rsp1.directSampling || rsp1.hardwareAgc || rsp1.tunerAgc || rsp1.ppmCorrection)
    }
}
