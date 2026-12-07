set pagination off
set confirm off
set width 0
file bin/kernel
set arch riscv:rv64
target remote localhost:1234
add-symbol-file obj/__user_hello.out

echo \n---- A. 停在 ecall 之前 ----\n
break *0x800132
continue
printf "PC = "
p/x $pc
x/i $pc
monitor info registers

echo \n---- B. 停在 __trapret 的 sret 之前 ----\n
break kern/trap/trapentry.S:130
continue
printf "PC = "
p/x $pc
x/i $pc
monitor info registers

echo \n---- C. 已回到用户态：ecall 的下一条指令 ----\n
break *0x800136
continue
printf "PC = "
p/x $pc
x/i $pc
monitor info registers

detach
quit
