#!/usr/bin/env bash
# Offline verification of the ColorOS 17 V2 A52s SM7325 OPlus CommunicationCenter HAL.
set -uo pipefail

HERE_VERIFY="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_VERIFY="$(cd "$HERE_VERIFY/.." && pwd)"
WORK="$HERE_VERIFY/build/verify_work"
mkdir -p "$WORK"
trap 'rm -rf "$WORK"' EXIT

BIN="${1:-$HERE_VERIFY/dist/vendor/bin/hw/vendor.oplus.hardware.communicationcenter-V2-service}"
[ -f "$BIN" ] || { echo "FAIL: $BIN does not exist"; exit 1; }

fail=0
check() {
    local name="$1"; shift
    if "$@" >/dev/null 2>&1; then
        echo "PASS  $name"
    else
        echo "FAIL  $name"
        fail=1
    fi
}

echo "== artifact =="
file "$BIN"

check "ELF64 AArch64 PIE" bash -c "file '$BIN' | grep -q 'ELF 64-bit LSB pie executable, ARM aarch64'"
check "Android linker64" bash -c "file '$BIN' | grep -q '/system/bin/linker64'"

echo
echo "== dynamic dependencies (strict LL-NDK) =="
NEEDED="$(llvm-readelf -d "$BIN" 2>/dev/null | grep NEEDED | sed 's/.*\[\(.*\)\]/\1/')"
echo "$NEEDED" | sed 's/^/  /'
for lib in $NEEDED; do
    case "$lib" in
        libc.so|libdl.so|libm.so|liblog.so|libbinder_ndk.so)
            echo "PASS  $lib is LL-NDK / bionic core" ;;
        *)
            echo "FAIL  $lib is NOT allowed in vendor LL-NDK binary"
            fail=1 ;;
    esac
done

echo
echo "== VINTF stability import =="
llvm-nm -D --undefined-only "$BIN" > "$WORK/undef.txt" 2>/dev/null
if grep -q 'AIBinder_markVintfStability' "$WORK/undef.txt"; then
    echo "PASS  AIBinder_markVintfStability imported"
else
    echo "FAIL  AIBinder_markVintfStability NOT imported (VINTF stability broken!)"
    fail=1
fi

echo
echo "== interface identity (ColorOS 17 V2) =="
llvm-strings -n 6 "$BIN" > "$WORK/strings.txt"
if grep -qx 'vendor.oplus.hardware.communicationcenter.IDmtpService' "$WORK/strings.txt"; then
    echo "PASS  AIDL descriptor matches vendor.oplus.hardware.communicationcenter.IDmtpService"
else
    echo "FAIL  IDmtpService descriptor missing"
    fail=1
fi
if grep -qx 'vendor.oplus.hardware.communicationcenter.IDmtpClient' "$WORK/strings.txt"; then
    echo "PASS  AIDL descriptor matches vendor.oplus.hardware.communicationcenter.IDmtpClient"
else
    echo "FAIL  IDmtpClient descriptor missing"
    fail=1
fi
if grep -qx '9b34403489135abb50dceaef4d0ab0929419e944' "$WORK/strings.txt"; then
    echo "PASS  ColorOS 17 V2 interface hash present"
else
    echo "FAIL  ColorOS 17 V2 interface hash missing"
    fail=1
fi
if grep -qx 'vendor.oplus.hardware.communicationcenter.IDmtpService/default' "$WORK/strings.txt"; then
    echo "PASS  service instance vendor.oplus.hardware.communicationcenter.IDmtpService/default present"
else
    echo "FAIL  service instance missing"
    fail=1
fi

echo
echo "== ABI parity vs donor V2-ndk.so (if present) =="
DONOR_NDK="$ROOT_VERIFY/../../Decompilation/oplus-communicationcenter/oplus-communicationcenter_V1/bin/vendor.oplus.hardware.communicationcenter-V2-ndk.so"
GEN_SVC_OBJ="$(find "$HERE_VERIFY/build/obj" -name '*IDmtpService.cpp.o' 2>/dev/null | head -n 1 || true)"
GEN_CLI_OBJ="$(find "$HERE_VERIFY/build/obj" -name '*IDmtpClient.cpp.o' 2>/dev/null | head -n 1 || true)"

if [ -f "$DONOR_NDK" ] && [ -n "$GEN_SVC_OBJ" ] && [ -f "$GEN_SVC_OBJ" ]; then
    llvm-nm -D --defined-only "$DONOR_NDK" | awk '$3 ~ /^_ZN4aidl.*13BpDmtpService[0-9]/ {print $3}' | sort -u > "$WORK/donor_svc.txt"
    llvm-nm --defined-only "$GEN_SVC_OBJ" | awk '$3 ~ /^_ZN4aidl.*13BpDmtpService[0-9]/ {print $3}' | sed 's/St6__ndk1/St3__1/g' | sort -u > "$WORK/gen_svc.txt"
    CNT="$(wc -l < "$WORK/donor_svc.txt")"
    if diff -u "$WORK/donor_svc.txt" "$WORK/gen_svc.txt" > "$WORK/svc_diff.txt"; then
        echo "PASS  BpDmtpService method signatures 100% identical to donor V2-ndk.so ($CNT/$CNT)"
    else
        echo "FAIL  BpDmtpService symbol mismatch vs donor V2-ndk.so:"
        cat "$WORK/svc_diff.txt"
        fail=1
    fi
else
    echo "SKIP  donor V2-ndk.so or generated IDmtpService.cpp.o not found"
fi

if [ -f "$DONOR_NDK" ] && [ -n "$GEN_CLI_OBJ" ] && [ -f "$GEN_CLI_OBJ" ]; then
    llvm-nm -D --defined-only "$DONOR_NDK" | awk '$3 ~ /^_ZN4aidl.*12BpDmtpClient[0-9]/ {print $3}' | sort -u > "$WORK/donor_cli.txt"
    llvm-nm --defined-only "$GEN_CLI_OBJ" | awk '$3 ~ /^_ZN4aidl.*12BpDmtpClient[0-9]/ {print $3}' | sed 's/St6__ndk1/St3__1/g' | sort -u > "$WORK/gen_cli.txt"
    CNT="$(wc -l < "$WORK/donor_cli.txt")"
    if diff -u "$WORK/donor_cli.txt" "$WORK/gen_cli.txt" > "$WORK/cli_diff.txt"; then
        echo "PASS  BpDmtpClient method signatures 100% identical to donor V2-ndk.so ($CNT/$CNT)"
    else
        echo "FAIL  BpDmtpClient symbol mismatch vs donor V2-ndk.so:"
        cat "$WORK/cli_diff.txt"
        fail=1
    fi
else
    echo "SKIP  donor V2-ndk.so or generated IDmtpClient.cpp.o not found"
fi

echo
echo "== forbidden proprietary / Treble-violation strings =="
for bad in \
    libdmtp.so \
    libcommcenterfw.so \
    libcommcenterutils.so \
    libprotobuf-cpp-lite \
    persist.sys. \
    /system/bin/service \
    /dev/block/by-name/; do
    if grep -qF "$bad" "$WORK/strings.txt"; then
        echo "FAIL  forbidden string still present: $bad"
        fail=1
    else
        echo "PASS  absent: $bad"
    fi
done

echo
if [ "$fail" -eq 0 ]; then
    echo "ALL CHECKS PASSED"
else
    echo "SOME CHECKS FAILED"
fi
exit "$fail"
