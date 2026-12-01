# 9GRadio HF+ RSP1 experimental build

The experimental APK is based on `v0.29.0` at `617397ca16e2d6e112fb15d9a5afff0aad0b604f`. Its package is `com.radiosport.ninegradio.hfplus.rsp1`, with an independent app data directory.

## Receiver controls

- The USB match is `1df7:2500`. In the RF tab, select **SDRplay 原版** for the original front end or **通用克隆版** for a compatible MSI2500/MSI001 board. The default is the original. Units can share their USB identifiers, so the choice is saved explicitly. Changing the choice reopens an active RSP1.
- The experimental tuning limits are 10 kHz–2 GHz. The app offers 2.0 and 2.4 MS/s, a 1.536 MHz RF filter, manual gain and the existing Float32 IQ processing and recording routes. The initial profile is 10 MHz AM at 2.0 MS/s. Clone RF performance depends on the board's circuit.
- The RSP1 frontend exposes manual gain. ADS-B continues to use the existing RTL/readsb UC8 route. RSP1 variants with other USB IDs and the RSP1A/RSP1B are outside this build's hardware scope.

## Software verification

Build with the `:app:assembleRsp1Preview` task and the regular Android toolchain. Run `:radio-core:test` and `:app:testRsp1PreviewUnitTest` for the JVM checks. The driver test uses a scripted libusb endpoint and does not require a connected receiver. With a GNU-compatible host C compiler on Windows, the command is:

```sh
zig cc -std=gnu11 -O2 -ffunction-sections -fdata-sections -Wl,--gc-sections \
  -Dmirisdr_STATIC -Iapp/src/main/cpp -Iapp/src/main/cpp/vendor/libmirisdr-5/include \
  -Iapp/src/main/cpp/vendor/libusb/libusb scripts/rsp1_driver_host_test.c \
  app/src/main/cpp/rsp1_driver.c -o rsp1-driver-test.exe
./rsp1-driver-test.exe
```

Hardware reception, Android USB authorization, RF calibration and continuous reception on real original or clone boards are unverified. APK and ELF alignment checks are static.

The release build passed 50 core and 119 app JVM tests. The simulated endpoint verified the two front-end register configurations, signed IQ values, sample counter wrap and gaps, ISO/bulk completion, partial submission failure, disconnect and register errors. The signed APK contains arm64-v8a, armeabi-v7a and x86_64. All 30 native files passed the static ELF alignment check and the APK passed `zipalign -c -P 16 4` and signature verification.
