# oplus-communicationcenter-hal

Native C++20 ColorOS 17 **V2** `vendor.oplus.hardware.communicationcenter.IDmtpService/default` AIDL HAL for **Samsung Galaxy A52s 5G (`a52sxq`, SM7325, `5.4.302-NovaKernel`, SELinux Enforcing `policyvers=31`)**.

## Purpose

On ColorOS 17, `com.oplus.subsys` (`com.oplus.dmtp.client.DmtpClient`) attempts to bind `vendor.oplus.hardware.communicationcenter.IDmtpService/default` (AIDL V2). When absent, it falls back to HIDL `vendor.oplus.hardware.communicationcenter_compat@1.{1,0}::IDmtpService` and retries on a `3.0s` timer loop, producing continuous `default_android_service` + `default_android_hwservice` SELinux AVCs.

Reverse-engineering OnePlus Ace 6 ColorOS 17's donor `commcenterd`, `libdmtp.so`, `libdmtp-protos-lite.so`, `vendor.oplus.hardware.communicationcenter-V2-ndk.so`, and Java callers (`oplus-subsystem-service.jar`, `OplusVirtualComm.apk`, `VirtualCommService.apk`) proved that `commcenterd` is a **pure user-space DMTP message broker** with zero modem/QMI/kernel-node dependencies.

This standalone implementation serves the exact ColorOS 17 AIDL V2 wire contract without any unshipped donor `.so` libraries (`libdmtp.so`, `libcommcenterfw.so`, `libprotobuf-cpp-lite-21.12.so`, `vendor.oplus.hardware.communicationcenter-V2-ndk.so`), eliminating both AIDL and HIDL fallback loops cleanly.

## Interface Contract

- **Service Instance:** `vendor.oplus.hardware.communicationcenter.IDmtpService/default`
- **Stability:** `@VintfStability` (`AIBinder_markVintfStability`)
- **Version:** `2`
- **Hash:** `9b34403489135abb50dceaef4d0ab0929419e944`
- **Methods:** All 23 `IDmtpService` methods (txns `1..18` sync, `19..23` `oneway`) and all 10 `IDmtpClient` `oneway` callbacks, verified 100% ABI-identical against donor `V2-ndk.so`.
- **Protocol Parity:**
  - All 13 ColorOS 17 `virtualcomm` businesses (`vmodem`, `ril0`–`ril2`, `imsril0`–`imsril1`, `datashred`, `phone`, `commcenter`, `cell0`–`cell1`, `cellims0`–`cellims1`) + `test`/`testbusiness`.
  - Pre-created `virtualcomm` topic and internal `commcenter` provider session on startup.
  - Self-contained 12-byte little-endian `DmtpFrame` codec (`0x55` V1 / `0x56` V2 `sentToDev`).
  - Self-contained protobuf wire encoder/decoder for `com.oplus.dmtp.protobuf.TopicBusiness` / `TopicBusinessItem`.
  - Exact request/response correlation (`reply = sessionId` on request, `reserve = serialNumb` on delivery) and system message handling (`64535` peer-died `{0x5E, 0xA1}` sentinel, `64538` remote `TopicBusiness` sync).
  - Leak-free, UAF-safe `AIBinder_linkToDeath` cleanup with callbacks always dispatched outside locks.

## Building & Testing

```bash
chmod +x standalone/build.sh standalone/verify.sh
./standalone/build.sh
```

Outputs (under `standalone/dist/vendor/`):
- `bin/hw/vendor.oplus.hardware.communicationcenter-V2-service` (stripped ARM64 PIE, strict LL-NDK: `libbinder_ndk.so`, `liblog.so`, `libdl.so`, `libc.so` + static `libc++_static.a`)
- `etc/init/vendor.oplus.hardware.communicationcenter-V2-service.rc` (`user system`, `group system radio`)
- `etc/vintf/manifest/manifest_oplus_communicationcenter_aidl.xml` (`<version>2</version>`)
- SELinux CIL fragment: `standalone/selinux/vendor_communicationcenter_sepolicy.cil.fragment`
