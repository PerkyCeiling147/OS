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
