#!/bin/bash
# ============================================================================
#  double-gdb.sh —— 自动观察 lab5 的 ecall / sret（双重 gdb 调试）
#
#  用法：
#     bash tools/double-gdb.sh               # 两遍都跑（约 40 秒）
#     PASS=1 bash tools/double-gdb.sh        # 只跑第一遍：内核视角 + QEMU trace
#     PASS=2 bash tools/double-gdb.sh        # 只跑第二遍：QEMU 内部调用栈
#     PROG=exit bash tools/double-gdb.sh     # 换用户程序
#
#  为什么分两遍（实测结论，不是设计偏好）：
#     第一遍只开一台 gdb（调 ucore），可以放心用断点，同时用
#     -trace enable=riscv_exception 记录 QEMU 视角的异常流水；
#     第二遍两台 gdb 同时开，但客户机侧【只用断点 + continue】。
#     如果第二台 gdb 带"自动 continue"的断点、第一台又对同一条指令做单步，
#     单步状态会被打断，客户机会一路跑飞。
#
#  产物（写到工程目录 dbg-out/，不用 /tmp：WSL 的 /tmp 是 tmpfs，关机就没了）：
#     dbg-out/pass1/guest.log     三个停留点：ecall 前 / sret 前 / 回到用户态后
#     dbg-out/pass1/trace.log     QEMU trace：每次异常一条
#     dbg-out/pass2/guest.log     客户机侧停留点（continue-only）
#     dbg-out/pass2/qemu_gdb.log  QEMU 内部：riscv_cpu_do_interrupt / helper_sret 调用栈
# ============================================================================
set -u

cd "$(dirname "$0")/.." || exit 1
PROG=${PROG:-hello}
PASS=${PASS:-all}
WORK=${WORK:-$PWD/dbg-out}
GDB=${GDB:-$(command -v gdb-multiarch || command -v riscv64-unknown-elf-gdb)}
USERELF=obj/__user_${PROG}.out

say() { printf '\n\033[1;36m===== %s =====\033[0m\n' "$*"; }

[ -n "${GDB:-}" ] || { echo "找不到 gdb-multiarch"; exit 1; }

# 首次运行、或换过用户程序之后，obj/ 里可能还没有目标文件，自动编译一次
if [ ! -f bin/kernel ] || [ ! -f "$USERELF" ]; then
    echo "检测到尚未编译（或缺少 $USERELF），先执行 make ..."
    if ! make > /tmp/dbg_build.log 2>&1; then
        echo "编译失败，见 /tmp/dbg_build.log"
        tail -5 /tmp/dbg_build.log
        exit 1
    fi
fi
[ -f bin/kernel ] || { echo "缺少 bin/kernel，先 make"; exit 1; }
[ -f "$USERELF" ] || { echo "缺少 $USERELF，先 make build-$PROG"; exit 1; }

# --- 从 ELF 里抽出 ecall 的精确地址（按源码行号下断点会落到 return 上，不准） ---
ECALL_HEX=$(riscv64-unknown-elf-objdump -d "$USERELF" \
    | awk '/<do_syscall>:/{f=1} f && /ecall/ && !/do_syscall/ {gsub(":","",$1); print $1; exit}')
if [ -z "$ECALL_HEX" ]; then
    ECALL_HEX=$(riscv64-unknown-elf-objdump -d "$USERELF" \
        | awk '/<syscall>:/{f=1} f && /ecall/ && !/syscall/ {gsub(":","",$1); print $1; exit}')
fi
if [ -z "$ECALL_HEX" ]; then
    ECALL_HEX=$(riscv64-unknown-elf-objdump -d "$USERELF" \
        | awk '/ecall/ && !/syscall/ && !/do_syscall/ {gsub(":","",$1); print $1; exit}')
fi
[ -n "$ECALL_HEX" ] || { echo "在 $USERELF 里找不到 ecall 指令"; exit 1; }
ECALL=$(printf '0x%x' $((16#$ECALL_HEX)))
AFTER=$(printf '0x%x' $((16#$ECALL_HEX + 4)))

# --- 计算 __trapret 里 sret 的源码行号（不同代码树行号不同，不能写死）---
SRET_LINE=$(grep -n '^[[:space:]]*sret[[:space:]]*$' kern/trap/trapentry.S | head -1 | cut -d: -f1)
SRET_LINE=${SRET_LINE:-134}

echo "gdb        : $GDB"
echo "用户程序   : $PROG  ($USERELF)"
echo "ecall 地址 : $ECALL   紧随其后的用户指令: $AFTER"
echo "sret 行号  : kern/trap/trapentry.S:$SRET_LINE"
echo "产物目录   : $WORK"

run_pass1() {
    local D="$WORK/pass1"
    rm -rf "$D"; mkdir -p "$D"
    say "PASS 1：内核视角（三个断点 + QEMU trace）"

    cat > "$D/guest.gdb" <<EOS
set pagination off
set confirm off
set width 0
file bin/kernel
set arch riscv:rv64
target remote localhost:1234
add-symbol-file $USERELF

echo \n---- A. 停在 ecall 之前 ----\n
break *$ECALL
continue
printf "PC = "
p/x \$pc
x/i \$pc
monitor info registers

echo \n---- B. 停在 __trapret 的 sret 之前 ----\n
break kern/trap/trapentry.S:$SRET_LINE
continue
printf "PC = "
p/x \$pc
x/i \$pc
monitor info registers

echo \n---- C. 已回到用户态：ecall 的下一条指令 ----\n
break *$AFTER
continue
printf "PC = "
p/x \$pc
x/i \$pc
monitor info registers

detach
quit
EOS

    pkill -9 -f 'qemu-system-riscv64.*ucore.img' 2>/dev/null
    sleep 1

    # < /dev/null 很关键：否则 QEMU 会去读终端 stdin，从 cmd 启动时会被
    # SIGTTIN 停住（STAT=T），表现为"无输出、不退出、timeout 也杀不掉"。
    qemu-system-riscv64 -machine virt -nographic -bios default \
        -kernel bin/ucore.img -s -S \
        -trace "enable=riscv_exception,file=$D/trace.log" \
        > "$D/qemu.out" 2>&1 < /dev/null &
    local QPID=$!
    disown "$QPID" 2>/dev/null
    sleep 3
    timeout 300 "$GDB" -q -nx -batch -x "$D/guest.gdb" > "$D/guest.log" 2>&1
    kill "$QPID" 2>/dev/null
    pkill -9 -f 'qemu-system-riscv64.*ucore.img' 2>/dev/null
    sleep 1

    say "PASS 1 三个停留点"
    grep -nE '^---- |^PC =|=> 0x' "$D/guest.log"
    echo
    say "PASS 1 关键 CSR"
    grep -nE '^ scause|^ sepc|^ sstatus|^ satp' "$D/guest.log"
    echo
    say "PASS 1 QEMU trace"
    head -3 "$D/trace.log" 2>/dev/null
    echo "  user_ecall 出现次数: $(grep -c 'user_ecall' "$D/trace.log" 2>/dev/null || echo 0)"
    echo "  注意：trace 里 epc 落在内核区间的那些是 ucore 调 SBI 的 S 态 ecall，"
    echo "        只有 epc = $ECALL 的才是本次用户态 ecall。"
    echo "日志: $D/"
}

run_pass2() {
    local D="$WORK/pass2"
    rm -rf "$D"; mkdir -p "$D"
    say "PASS 2：QEMU 视角（客户机只用断点 + continue）"

    cat > "$D/qemu.gdb" <<'EOS'
set pagination off
set confirm off
set width 0
set breakpoint pending on

# 本机一次运行会命中几千次异常。不能每次都 bt：几千轮 ptrace 停走会把超时耗光，
# 客户机侧就只能走到第一个停留点。所以只对前 2 次做完整 dump，其余仅计数。
set $n_int = 0
break riscv_cpu_do_interrupt
commands
  silent
  set $n_int = $n_int + 1
  if $n_int <= 2
    printf "\n===== [QEMU] riscv_cpu_do_interrupt  第 %d 次命中 =====\n", $n_int
    bt 6
    printf "---- x/8i $pc ----\n"
    x/8i $pc
  end
  if ($n_int % 100) == 0
    printf "[qemu] 累计 riscv_cpu_do_interrupt = %d\n", $n_int
  end
  continue
end

set $n_sret = 0
break helper_sret
commands
  silent
  set $n_sret = $n_sret + 1
  if $n_sret <= 2
    printf "\n===== [QEMU] helper_sret  第 %d 次命中 =====\n", $n_sret
    bt 6
    printf "---- x/8i $pc ----\n"
    x/8i $pc
  end
  if ($n_sret % 100) == 0
    printf "[qemu] 累计 helper_sret = %d\n", $n_sret
  end
  continue
end

run
EOS

    cat > "$D/guest.gdb" <<EOS
set pagination off
set confirm off
set width 0
file bin/kernel
set arch riscv:rv64
target remote localhost:1234
add-symbol-file $USERELF

break *$ECALL

echo \n[A] 停到 ecall 之前\n
continue
printf "PC = "
p/x \$pc

# 注意：*AFTER 必须在"已经进入用户态"之后再下断点。
# 复位时用户页还没映射，gdb 往 \$AFTER 写断点会失败且不会重试。
break kern/trap/trapentry.S:$SRET_LINE
break *$AFTER

echo \n[B] 停到 sret 之前\n
continue
printf "PC = "
p/x \$pc

echo \n[完成] 客户机侧两点已记录；"回到用户态"那一点由 PASS 1 的 C 精确给出\n

detach
quit
EOS

    pkill -9 -f 'qemu-system-riscv64.*ucore.img' 2>/dev/null
    sleep 1

    "$GDB" -q -nx -x "$D/qemu.gdb" --args qemu-system-riscv64 \
        -machine virt -nographic -bios default -kernel bin/ucore.img -s -S \
        > "$D/qemu_gdb.log" 2>&1 < /dev/null &
    local GPID=$!
    disown "$GPID" 2>/dev/null
    sleep 3
    timeout 300 "$GDB" -q -nx -batch -x "$D/guest.gdb" > "$D/guest.log" 2>&1
    kill "$GPID" 2>/dev/null
    pkill -9 -f 'qemu-system-riscv64.*ucore.img' 2>/dev/null
    sleep 1

    say "PASS 2 客户机侧停留点"
    grep -nE '^\[|^PC =|Breakpoint [0-9]+,' "$D/guest.log"
    echo
    say "PASS 2 QEMU 侧命中次数"
    echo "  riscv_cpu_do_interrupt: $(grep -o '累计 riscv_cpu_do_interrupt = [0-9]*' "$D/qemu_gdb.log" 2>/dev/null | tail -1 | grep -o '[0-9]*$' || echo '少于 100')"
    echo "  helper_sret           : $(grep -o '累计 helper_sret = [0-9]*' "$D/qemu_gdb.log" 2>/dev/null | tail -1 | grep -o '[0-9]*$' || echo '少于 100')"
    echo
    say "PASS 2 QEMU 侧调用栈（前 2 次）"
    grep -nE '===== \[QEMU\]|^#[0-9]' "$D/qemu_gdb.log" | head -16
    echo "日志: $D/"
}

case "$PASS" in
    1) run_pass1 ;;
    2) run_pass2 ;;
    *) run_pass1; run_pass2 ;;
esac

say "完成，全部日志在 $WORK/"
exit 0
