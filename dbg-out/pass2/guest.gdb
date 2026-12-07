set pagination off
set confirm off
set width 0
file bin/kernel
set arch riscv:rv64
target remote localhost:1234
add-symbol-file obj/__user_hello.out

break *0x800132

echo \n[A] 停到 ecall 之前\n
continue
printf "PC = "
p/x $pc

# 注意：*AFTER 必须在"已经进入用户态"之后再下断点。
# 复位时用户页还没映射，gdb 往 $AFTER 写断点会失败且不会重试。
break kern/trap/trapentry.S:130
break *0x800136

echo \n[B] 停到 sret 之前\n
continue
printf "PC = "
p/x $pc

echo \n[完成] 客户机侧两点已记录；"回到用户态"那一点由 PASS 1 的 C 精确给出\n

detach
quit
