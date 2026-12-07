#include <stdio.h>
#include <ulib.h>

#define INITIAL_VALUE 0x11111111
#define CHILD_VALUE   0x22222222
#define GRAND_VALUE   0x33333333

__attribute__((aligned(4096)))
volatile int shared_var = INITIAL_VALUE;

static void
dump_cow_state(const char *tag)
{
    cprintf("COW_BEGIN:%s:value=0x%x:va=0x%lx\n",
            tag, shared_var, (uintptr_t)&shared_var);
    print_pgdir();
    cprintf("COW_END:%s\n", tag);
}

int
main(void)
{
    int pid, grand_pid;

    pid = fork();
    assert(pid >= 0);
    if (pid == 0)
    {
        dump_cow_state("child_before");

        /* 从已经处于 COW 的子进程再次 fork，验证 COW 继承。 */
        grand_pid = fork();
        assert(grand_pid >= 0);
        if (grand_pid == 0)
        {
            dump_cow_state("grand_before");
            shared_var = GRAND_VALUE;
            dump_cow_state("grand_after");
            exit(0);
        }

        assert(waitpid(grand_pid, NULL) == 0);
        shared_var = CHILD_VALUE;
        dump_cow_state("child_after");
        exit(0);
    }

    assert(waitpid(pid, NULL) == 0);
    dump_cow_state("parent_after");

    assert(shared_var == INITIAL_VALUE);
    cprintf("cowtest pass.\n");
    return 0;
}
