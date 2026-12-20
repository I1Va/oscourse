#!/usr/bin/env bash
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
KERNEL="$ROOT/obj/kern/kernel"

SMP=4
UBSAN=0
LEGACY=0
QEMU_EXIT=0
BUILD=1
TIMEOUT=120

usage() {
    cat <<EOF
usage: $0 [options]

  --smp N          number of vCPUs (2..8, default 4)
  --ubsan          build and run with UBSAN (KUBSAN=1)
  --legacy         SMP_TESTS=0 SMP_LEGACY_ENVS=1 (run prog/test1..3)
  --qemu-exit      SMPTEST_QEMU_EXIT=1 + isa-debug-exit (exit 1 = PASS, 3 = FAIL)
  --timeout SEC    QEMU timeout (default 120)
  --no-build       reuse obj/kern/kernel
  -h, --help       this help
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        --smp) SMP=${2:?}; shift 2 ;;
        --ubsan) UBSAN=1; shift ;;
        --legacy) LEGACY=1; shift ;;
        --qemu-exit) QEMU_EXIT=1; shift ;;
        --timeout) TIMEOUT=${2:?}; shift 2 ;;
        --no-build) BUILD=0; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
done

case "$SMP" in
    2|3|4|5|6|7|8) ;;
    *) echo "--smp must be between 2 and 8 (NCPU=8)" >&2; exit 2 ;;
esac

if [ "$BUILD" = 1 ]; then
    make_args=(-C "$ROOT" -j"$(nproc)" ARCHS=X64 JOSLLVM=1)
    [ "$UBSAN" = 1 ] && make_args+=(KUBSAN=1)

    defs=()
    [ "$LEGACY" = 1 ] && defs+=("-DSMP_TESTS=0" "-DSMP_LEGACY_ENVS=1")
    [ "$QEMU_EXIT" = 1 ] && defs+=("-DSMPTEST_QEMU_EXIT=1")
    if [ ${#defs[@]} -gt 0 ]; then
        make_args+=("DEFS=${defs[*]}")
    fi

    echo "== building kernel (UBSAN=$UBSAN LEGACY=$LEGACY QEMU_EXIT=$QEMU_EXIT)"
    make "${make_args[@]}" qemu-images
else
    [ -f "$KERNEL" ] || { echo "kernel not built: $KERNEL" >&2; exit 2; }
    make -C "$ROOT" ARCHS=X64 -o obj/kern/kernel qemu-images
fi

LOG_DIR="$ROOT/out/smp-tests"
mkdir -p "$LOG_DIR"
LOG="$LOG_DIR/smp-${SMP}cpu-$(date +%Y%m%d-%H%M%S).log"

qemu_args=(-M q35 -cpu Nehalem -m 512M -display none -serial stdio
           -no-reboot -smp "$SMP"
           -bios "$ROOT/LoaderPkg/Binaries/OVMF-X64.fd"
           -hda "fat:rw:$ROOT/LoaderPkg/ESP")
[ "$QEMU_EXIT" = 1 ] && qemu_args+=(-device isa-debug-exit,iobase=0xf4,iosize=0x04)

echo "== running QEMU (UEFI, smp=$SMP, timeout=${TIMEOUT}s)"
set +e
TMPDIR="$LOG_DIR" timeout "$TIMEOUT" qemu-system-x86_64 "${qemu_args[@]}" >"$LOG" 2>&1
rc=$?
set -e

pass=0
if [ "$LEGACY" = 1 ]; then
    if grep -q "TEST2 LOADED" "$LOG" &&
       ! grep -qE "kernel panic|unhandled trap|assertion failed" "$LOG"; then
        pass=1
    fi
else
    if grep -q "\[SMPTEST\] RESULT: PASS" "$LOG" &&
       ! grep -q "runtime error" "$LOG" &&
       ! grep -qE "kernel panic|unhandled trap|assertion failed" "$LOG"; then
        pass=1
    fi
fi

echo "== QEMU exit code: $rc (124 = timeout, expected without --qemu-exit)"
echo "== log: $LOG"
if [ "$LEGACY" = 1 ]; then
    grep -E "TEST2|SMP: .*CPUs online|SMPTEST" "$LOG" | tail -10 || true
else
    grep -E "SMP: .*CPUs online|SMPTEST" "$LOG" | tail -20 || true
fi
grep -n "runtime error\|kernel panic\|unhandled trap" "$LOG" | tail -10 || true

if [ "$QEMU_EXIT" = 1 ] && [ "$LEGACY" = 0 ] && [ "$rc" != 1 ]; then
    pass=0
fi

if [ "$pass" = 1 ]; then
    echo "== RESULT: PASS"
    exit 0
else
    echo "== RESULT: FAIL"
    echo "== tail of the log:"
    tail -40 "$LOG" || true
    exit 1
fi
