package com.radiosport.ninegradio.source

import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager
import com.radiosport.ninegradio.usb.RtlSdrDevice

object UsbSources {
    fun isSupported(device: UsbDevice) = Rsp1Source.isSupported(device) ||
        AirspyHfSource.isSupported(device) || RtlSdrDevice.isSupported(device)

    fun create(manager: UsbManager, device: UsbDevice, frontEnd: Rsp1FrontEnd): IqSource = when {
        Rsp1Source.isSupported(device) -> Rsp1Source(manager, device, frontEnd)
        AirspyHfSource.isSupported(device) -> AirspyHfSource(manager, device)
        else -> RtlSdrDeviceSource(manager, device)
    }

    fun name(device: UsbDevice) = when {
        Rsp1Source.isSupported(device) -> Rsp1Source.NAME
        AirspyHfSource.isSupported(device) -> "Airspy HF+ Discovery"
        else -> RtlSdrDevice.getDeviceName(device)
    }
}
