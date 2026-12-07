#!/bin/sh

set -eu

ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
cd "$ROOT"

LOG=.cowtest.out
QEMU_BIN=${QEMU:-qemu-system-riscv64}
PASS_COUNT=0
FAIL_COUNT=0

pass()
{
    PASS_COUNT=$((PASS_COUNT + 1))
    printf 'PASS  %s\n' "$1"
}

fail()
{
    FAIL_COUNT=$((FAIL_COUNT + 1))
    printf 'FAIL  %s\n' "$1"
}

check_eq()
{
    name=$1
    expected=$2
    actual=$3
    if [ "$actual" = "$expected" ]; then
        pass "$name"
    else
        fail "$name (expected=$expected actual=$actual)"
    fi
}

check_ne()
{
    name=$1
    unexpected=$2
    actual=$3
    if [ -n "$actual" ] && [ "$actual" != "$unexpected" ]; then
        pass "$name"
    else
        fail "$name (unexpected=$unexpected actual=$actual)"
    fi
}

marker_value()
{
    tag=$1
    awk -F: -v tag="$tag" '
        $1 == "COW_BEGIN" && $2 == tag {
            split($3, a, "=");
            print a[2];
            exit;
        }
    ' "$LOG"
}

marker_va()
{
    tag=$1
    awk -F: -v tag="$tag" '
        $1 == "COW_BEGIN" && $2 == tag {
            split($4, a, "=");
            print a[2];
            exit;
        }
    ' "$LOG"
}

mapping_pa()
{
    tag=$1
    addr=$2
    awk -v tag="$tag" -v addr="$addr" '
        function norm_hex(value) {
            sub(/^0x/, "", value);
            sub(/^0+/, "", value);
            return value;
        }
        index($0, "COW_BEGIN:" tag ":") == 1 {
            active = 1;
            next;
        }
        active && $0 == "COW_END:" tag {
            exit;
        }
        active && $1 == "va" && norm_hex($2) == norm_hex(addr) {
            value = $5;
            sub(/,$/, "", value);
            print value;
            exit;
        }
    ' "$LOG"
}

mapping_perm()
{
    tag=$1
    addr=$2
    awk -v tag="$tag" -v addr="$addr" '
        function norm_hex(value) {
            sub(/^0x/, "", value);
            sub(/^0+/, "", value);
            return value;
        }
        index($0, "COW_BEGIN:" tag ":") == 1 {
            active = 1;
            next;
        }
        active && $0 == "COW_END:" tag {
            exit;
        }
        active && $1 == "va" && norm_hex($2) == norm_hex(addr) {
            print $7;
            exit;
        }
    ' "$LOG"
}

has_bit()
{
    value=$(( $1 ))
    [ $((value & $2)) -ne 0 ]
}

printf 'Building cowtest...\n'
make clean
make build-cowtest

if [ -n "${COW_LOG:-}" ]; then
    LOG=$COW_LOG
    printf 'Using existing QEMU log: %s\n' "$LOG"
else
    rm -f "$LOG"
    printf 'Running QEMU...\n'
    timeout 40 "$QEMU_BIN" \
        -machine virt \
        -nographic \
        -bios default \
        -kernel bin/ucore.img \
        -monitor null \
        -no-reboot \
        -serial "file:$LOG"
fi

if [ ! -s "$LOG" ]; then
    echo "FAIL  QEMU serial output is empty"
    exit 1
fi

if grep -q '^cowtest pass\.$' "$LOG"; then
    pass "cowtest program finished"
else
    fail "cowtest program did not finish"
fi

if grep -q '^init check memory pass\.$' "$LOG"; then
    pass "all process memory was reclaimed"
else
    fail "memory check did not pass"
fi

CHILD_VA=$(marker_va child_before)
GRAND_VA=$(marker_va grand_before)
PARENT_VA=$(marker_va parent_after)

check_eq "all states inspect the same virtual page" "$CHILD_VA" "$GRAND_VA"
check_eq "parent still inspects the same virtual page" "$CHILD_VA" "$PARENT_VA"

check_eq "child initial value" "0x11111111" "$(marker_value child_before)"
check_eq "grandchild inherited initial value" "0x11111111" "$(marker_value grand_before)"
check_eq "grandchild write value" "0x33333333" "$(marker_value grand_after)"
check_eq "child write value" "0x22222222" "$(marker_value child_after)"
check_eq "parent value remains isolated" "0x11111111" "$(marker_value parent_after)"

CHILD_PA=$(mapping_pa child_before "$CHILD_VA")
CHILD_PERM=$(mapping_perm child_before "$CHILD_VA")

GRAND_BEFORE_PA=$(mapping_pa grand_before "$GRAND_VA")
GRAND_BEFORE_PERM=$(mapping_perm grand_before "$GRAND_VA")

GRAND_AFTER_PA=$(mapping_pa grand_after "$GRAND_VA")
GRAND_AFTER_PERM=$(mapping_perm grand_after "$GRAND_VA")

CHILD_AFTER_PA=$(mapping_pa child_after "$CHILD_VA")
CHILD_AFTER_PERM=$(mapping_perm child_after "$CHILD_VA")

PARENT_AFTER_PA=$(mapping_pa parent_after "$PARENT_VA")
PARENT_AFTER_PERM=$(mapping_perm parent_after "$PARENT_VA")

check_eq "child and grandchild initially share one page" "$CHILD_PA" "$GRAND_BEFORE_PA"
check_ne "grandchild write creates a private page" "$CHILD_PA" "$GRAND_AFTER_PA"
check_ne "child write creates a private page" "$CHILD_PA" "$CHILD_AFTER_PA"
check_eq "parent page remains original after descendants write" "$CHILD_PA" "$PARENT_AFTER_PA"

if has_bit "$CHILD_PERM" 0x100; then
    pass "initial child PTE has COW"
else
    fail "initial child PTE lacks COW"
fi

if has_bit "$CHILD_PERM" 0x004; then
    fail "initial child PTE is still writable"
else
    pass "initial child PTE is read-only"
fi

if has_bit "$GRAND_BEFORE_PERM" 0x100; then
    pass "second fork inherits COW"
else
    fail "second fork lost COW"
fi

if has_bit "$GRAND_AFTER_PERM" 0x004; then
    pass "grandchild private page is writable"
else
    fail "grandchild private page is not writable"
fi

if has_bit "$GRAND_AFTER_PERM" 0x100; then
    fail "grandchild private page still has COW"
else
    pass "grandchild private page cleared COW"
fi

if has_bit "$CHILD_AFTER_PERM" 0x004; then
    pass "child private page is writable"
else
    fail "child private page is not writable"
fi

if has_bit "$CHILD_AFTER_PERM" 0x100; then
    fail "child private page still has COW"
else
    pass "child private page cleared COW"
fi

printf '\nCOW test: %d passed, %d failed\n' "$PASS_COUNT" "$FAIL_COUNT"

if [ "$FAIL_COUNT" -ne 0 ]; then
    echo "Serial log: $LOG"
    exit 1
fi
