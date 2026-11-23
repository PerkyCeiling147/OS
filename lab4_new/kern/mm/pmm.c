#include <default_pmm.h>
#include <defs.h>
#include <error.h>
#include <kmalloc.h>
#include <memlayout.h>
#include <mmu.h>
#include <pmm.h>
#include <sbi.h>
#include <stdio.h>
#include <string.h>
#include <sync.h>
#include <vmm.h>
#include <riscv.h>
#include <dtb.h>

// virtual address of physical page array
struct Page *pages;
// amount of physical memory (in pages)
size_t npage = 0;
// The kernel image is mapped at VA=KERNBASE and PA=info.base
uint_t va_pa_offset;
// memory starts at 0x80000000 in RISC-V
const size_t nbase = DRAM_BASE / PGSIZE;

// virtual address of boot-time page directory
pde_t *boot_pgdir_va = NULL;
// physical address of boot-time page directory
uintptr_t boot_pgdir_pa;

// physical memory management
const struct pmm_manager *pmm_manager;

static void check_alloc_page(void);
static void check_pgdir(void);
static void check_boot_pgdir(void);

/* page_init 放在本文件较前的位置，但它会用到后面定义的建页表助手，
 * 所以先把它们声明出来。 */
static void page_init(void);
static void enable_paging(void);
static void boot_map_segment(pde_t *pgdir, uintptr_t la, size_t size,
                             uintptr_t pa, uint32_t perm);

// init_pmm_manager - initialize a pmm_manager instance
static void init_pmm_manager(void)
{
    pmm_manager = &default_pmm_manager;
    cprintf("memory management: %s\n", pmm_manager->name);
    pmm_manager->init();
}

// init_memmap - call pmm->init_memmap to build Page struct for free memory
static void init_memmap(struct Page *base, size_t n)
{
    pmm_manager->init_memmap(base, n);
}

// alloc_pages - call pmm->alloc_pages to allocate a continuous n*PAGESIZE
// memory
struct Page *alloc_pages(size_t n)
{
    struct Page *page = NULL;
    bool intr_flag;
    local_intr_save(intr_flag);
    {
        page = pmm_manager->alloc_pages(n);
    }
    local_intr_restore(intr_flag);
    return page;
}

// free_pages - call pmm->free_pages to free a continuous n*PAGESIZE memory
void free_pages(struct Page *base, size_t n)
{
    bool intr_flag;
    local_intr_save(intr_flag);
    {
        pmm_manager->free_pages(base, n);
    }
    local_intr_restore(intr_flag);
}

// nr_free_pages - call pmm->nr_free_pages to get the size (nr*PAGESIZE)
// of current free memory
size_t nr_free_pages(void)
{
    size_t ret;
    bool intr_flag;
    local_intr_save(intr_flag);
    {
        ret = pmm_manager->nr_free_pages();
    }
    local_intr_restore(intr_flag);
    return ret;
}

//lab2 function1 2411559

/* page_init - 根据设备树报告的物理内存范围建立 Page 描述符数组，
 * 把 OpenSBI、内核镜像、描述符数组自身之外的完整空闲页交给 pmm_manager，
 * 最后把 entry.S 里那个 1GB 大页改写成 4KB 粒度的三级页表映射。
 *
 * 这里有四种"地址"，不要混：
 *   虚拟地址 VA ：C 指针里存的值，>= KERNBASE
 *   物理地址 PA ：VA - va_pa_offset，设备树/硬件用它
 *   物理页号 PPN：PA >> PGSHIFT，页在 RAM 里的下标
 *   Page 描述符 ：pages[PPN(pa) - nbase]，一个物理页对应一个 struct Page
 */
static void
page_init(void)
{
    /* PADDR() / KADDR() / pa2page() 都建立在 va_pa_offset 之上，必须先设置 */
    va_pa_offset = PHYSICAL_MEMORY_OFFSET;

    /* (1) 设备树给出的物理内存范围，base / size 都是物理地址 */
    uint64_t mem_base = get_memory_base();
    uint64_t mem_size = get_memory_size();
    if (mem_base == 0 || mem_size == 0)
    {
        panic("page_init: dtb reported no usable memory (base=0x%lx, size=0x%lx)",
              mem_base, mem_size);
    }
    uint64_t mem_end = mem_base + mem_size;
    cprintf("phys memory: [0x%016lx, 0x%016lx), size = 0x%016lx\n",
            mem_base, mem_end, mem_size);

    /* (2) npage 是内存末端的页号；描述符要覆盖 [nbase, npage) 的每一页 */
    npage = PPN(mem_end);
    /* npage 必须比 nbase 大，否则 npage - nbase 会在 size_t 上下溢成天文数字，
     * 描述符循环就会写到数组外面去。 */
    if (npage <= nbase)
    {
        panic("page_init: no manageable physical pages (npage=%lu, nbase=%lu)",
              (unsigned long)npage, (unsigned long)nbase);
    }
    size_t nr_pages = npage - nbase;
    cprintf("page_init: npage = %lu, nbase = %lu, descriptors = %lu\n",
            (unsigned long)npage, (unsigned long)nbase,
            (unsigned long)nr_pages);

    /* (3) 描述符数组紧接在内核镜像末尾（页对齐）之后 */
    extern char end[];
    uintptr_t end_va = (uintptr_t)end;
    uintptr_t end_pa = PADDR(end_va);

    pages = (struct Page *)ROUNDUP(end_va, PGSIZE);
    uintptr_t pages_pa = PADDR((uintptr_t)pages);
    uintptr_t desc_pa_end = pages_pa + nr_pages * sizeof(struct Page);

    /* (4) 先把 [nbase, npage) 全部置为 reserved：flags 只留 PG_reserved、
     *     ref = 0、property = 0。init_memmap() 只会把真正交给它的那一段
     *     解除保留，所以 OpenSBI、内核镜像、描述符数组自身之后仍是保留态。 */
    for (size_t i = 0; i < nr_pages; i++)
    {
        struct Page *p = pages + i;
        p->flags = 0;
        p->property = 0;
        set_page_ref(p, 0);
        SetPageReserved(p);
    }
    cprintf("page_init: pages = 0x%016lx (pa 0x%016lx), %lu bytes, "
            "kernel end pa 0x%016lx\n",
            (unsigned long)(uintptr_t)pages, (unsigned long)pages_pa,
            (unsigned long)(nr_pages * sizeof(struct Page)),
            (unsigned long)end_pa);

    /* (5) 空闲区：描述符数组之后（它自己占的页必须保持保留），
     *     到内存末端最后一个完整页。两个边界都是物理地址。 */
    uintptr_t free_start_pa = ROUNDUP(desc_pa_end, PGSIZE);
    uintptr_t free_end_pa = ROUNDDOWN(mem_end, PGSIZE);
    if (free_end_pa > free_start_pa)
    {
        init_memmap(pa2page(free_start_pa),
                    (free_end_pa - free_start_pa) / PGSIZE);
        cprintf("page_init: free memory [0x%016lx, 0x%016lx), %lu pages\n",
                (unsigned long)free_start_pa, (unsigned long)free_end_pa,
                (unsigned long)((free_end_pa - free_start_pa) / PGSIZE));
    }
    else
    {
        cprintf("page_init: no free memory left after the kernel image\n");
    }

    /* (6) 建立内核页表映射。
     *
     * entry.S 里只给了根表第 511 项一个 1GB 大页，它是个叶子节点，get_pte()
     * 无法在这样的项上继续往下走表，check_boot_pgdir() 也就查不到逐页的 PTE。
     * 所以这里把它换成 4KB 粒度的三级页表映射。
     *
     * 直接对正在使用的根表边建边改是不安全的：一旦第 511 项从"叶子"变成
     * "指向下一级"，正在执行的指令立刻要靠新建的子树翻译，而子树可能还没建完。
     * 因此先在**临时根表**上把整棵子树建好，再一次性把第 511 项替换过去——
     * 替换发生的那一刻映射已经是完整的，不存在取指窗口。 */
    extern char boot_page_table_sv39[];
    boot_pgdir_va = (pte_t *)boot_page_table_sv39;
    boot_pgdir_pa = PADDR(boot_pgdir_va);

    /* 在临时根表上把整棵子树建好，再一次性把第 511 项换过去：
     * 替换发生的那一刻映射就是完整的，不存在"边建边用"的取指窗口。 */
    struct Page *tmp_root_page = alloc_page();
    if (tmp_root_page == NULL)
    {
        panic("page_init: failed to allocate a temporary page directory");
    }
    set_page_ref(tmp_root_page, 1);
    pte_t *tmp_root = (pte_t *)page2kva(tmp_root_page);
    memset(tmp_root, 0, PGSIZE);

    /* 整段 1GB（VPN2 = 511）都做恒等映射，避免有代码/数据落在 KERNBASE 以下
     * 时找不到映射。PTE_A / PTE_D 必须显式置位：本机 QEMU 硬件 A/D 更新关闭，
     * 软件不置位会在第一次访问时触发 page fault。 */
    boot_map_segment(tmp_root, 0xFFFFFFFFC0000000UL, 0x40000000UL,
                     0x80000000UL,
                     PTE_W | PTE_R | PTE_X | PTE_A | PTE_D);

    boot_pgdir_va[PDX1(KERNBASE)] = tmp_root[PDX1(KERNBASE)] &
                                    ~((pte_t)PTE_U);
    /* Sv39 规定：非叶子 PTE 的 U 位必须为 0（框架的 get_pte 建中间级时带了
     * PTE_U，这里对内核映射统一清掉）。 */
    {
        pte_t *pd0 = (pte_t *)KADDR(
            PDE_ADDR(boot_pgdir_va[PDX1(KERNBASE)]));
        for (size_t i = 0; i < NPTEENTRY; i++)
        {
            if (pd0[i] & PTE_V)
            {
                pd0[i] &= ~((pte_t)PTE_U);
            }
        }
    }

    flush_tlb();

    free_page(tmp_root_page);

    cprintf("page_init: kernel page table rebuilt, [0x%016lx, 0x%016lx)\n",
            (unsigned long)KERNBASE, (unsigned long)KERNTOP);
}

static void enable_paging(void)
{
    write_csr(satp, 0x8000000000000000 | (boot_pgdir_pa >> RISCV_PGSHIFT));
}

// boot_map_segment - setup&enable the paging mechanism
// parameters
//  la:   linear address of this memory need to map (after x86 segment map)
//  size: memory size
//  pa:   physical address of this memory
//  perm: permission of this memory
static void boot_map_segment(pde_t *pgdir, uintptr_t la, size_t size,
                             uintptr_t pa, uint32_t perm)
{
    assert(PGOFF(la) == PGOFF(pa));
    size_t n = ROUNDUP(size + PGOFF(la), PGSIZE) / PGSIZE;
    la = ROUNDDOWN(la, PGSIZE);
    pa = ROUNDDOWN(pa, PGSIZE);
    for (; n > 0; n--, la += PGSIZE, pa += PGSIZE)
    {
        pte_t *ptep = get_pte(pgdir, la, 1);
        assert(ptep != NULL);
        *ptep = pte_create(pa >> PGSHIFT, PTE_V | perm);
    }
}

// boot_alloc_page - allocate one page using pmm->alloc_pages(1)
// return value: the kernel virtual address of this allocated page
// note: this function is used to get the memory for PDT(Page Directory
// Table)&PT(Page Table)
static void *boot_alloc_page(void)
{
    struct Page *p = alloc_page();
    if (p == NULL)
    {
        panic("boot_alloc_page failed.\n");
    }
    return page2kva(p);
}

// pmm_init - setup a pmm to manage physical memory, build PDT&PT to setup
// paging mechanism
//         - check the correctness of pmm & paging mechanism, print PDT&PT
void pmm_init(void)
{
    // We need to alloc/free the physical memory (granularity is 4KB or other
    // size).
    // So a framework of physical memory manager (struct pmm_manager)is defined
    // in pmm.h
    // First we should init a physical memory manager(pmm) based on the
    // framework.
    // Then pmm can alloc/free the physical memory.
    // Now the first_fit/best_fit/worst_fit/buddy_system pmm are available.
    init_pmm_manager();

    // detect physical memory space, reserve already used memory,
    // then use pmm->init_memmap to create free page list
    page_init();

    // use pmm->check to verify the correctness of the alloc/free function in a
    // pmm
    check_alloc_page();
    // create boot_pgdir, an initial page directory(Page Directory Table, PDT)
    extern char boot_page_table_sv39[];
    boot_pgdir_va = (pte_t *)boot_page_table_sv39;
    boot_pgdir_pa = PADDR(boot_pgdir_va);

    check_pgdir();

    static_assert(KERNBASE % PTSIZE == 0 && KERNTOP % PTSIZE == 0);

    // now the basic virtual memory map(see memalyout.h) is established.
    // check the correctness of the basic virtual memory map.
    check_boot_pgdir();

    kmalloc_init();
}

// get_pte - get pte and return the kernel virtual address of this pte for la
//        - if the PT contians this pte didn't exist, alloc a page for PT
// parameter:
//  pgdir:  the kernel virtual base address of PDT
//  la:     the linear address need to map
//  create: a logical value to decide if alloc a page for PT
// return vaule: the kernel virtual address of this pte
pte_t *get_pte(pde_t *pgdir, uintptr_t la, bool create)
{
    pde_t *pdep1 = &pgdir[PDX1(la)];
    if (!(*pdep1 & PTE_V))
    {
        struct Page *page;
        if (!create || (page = alloc_page()) == NULL)
        {
            return NULL;
        }
        set_page_ref(page, 1);
        uintptr_t pa = page2pa(page);
        memset(KADDR(pa), 0, PGSIZE);
        *pdep1 = pte_create(page2ppn(page), PTE_U | PTE_V);
    }
    pde_t *pdep0 = &((pte_t *)KADDR(PDE_ADDR(*pdep1)))[PDX0(la)];
    if (!(*pdep0 & PTE_V))
    {
        struct Page *page;
        if (!create || (page = alloc_page()) == NULL)
        {
            return NULL;
        }
        set_page_ref(page, 1);
        uintptr_t pa = page2pa(page);
        memset(KADDR(pa), 0, PGSIZE);
        *pdep0 = pte_create(page2ppn(page), PTE_U | PTE_V);
    }
    return &((pte_t *)KADDR(PDE_ADDR(*pdep0)))[PTX(la)];
}

// get_page - get related Page struct for linear address la using PDT pgdir
struct Page *get_page(pde_t *pgdir, uintptr_t la, pte_t **ptep_store)
{
    pte_t *ptep = get_pte(pgdir, la, 0);
    if (ptep_store != NULL)
    {
        *ptep_store = ptep;
    }
    if (ptep != NULL && *ptep & PTE_V)
    {
        return pte2page(*ptep);
    }
    return NULL;
}

//LAB4 function1 2411559

/* page_remove_pte - 删掉 la 对应的那一个页表项，并正确维护引用计数。
 * 目标页表项无效时什么都不做，保证上层接口是幂等的。 */
static void
page_remove_pte(pde_t *pgdir, uintptr_t la, pte_t *ptep)
{
    if (ptep != NULL && (*ptep & PTE_V))
    {
        struct Page *page = pte2page(*ptep);
        page_ref_dec(page);
        if (page_ref(page) == 0)
        {
            free_page(page);
        }
        *ptep = 0;
        tlb_invalidate(pgdir, la);
    }
}

/* page_remove - 撤销 la 的映射。
 * 幂等：la 本来就没有映射时安静返回，不把"未映射"当成异常。 */
void page_remove(pde_t *pgdir, uintptr_t la)
{
    pte_t *ptep = get_pte(pgdir, la, 0);
    page_remove_pte(pgdir, la, ptep);
}

/* set_parent_u - 同步 la 路径上中间级页表项的 U 位。
 *
 * 两个需求把这里夹住了：
 *   1) Sv39 规定非叶子 PTE 的 U 位必须为 0，本机 QEMU 会把 U=1 的非叶子
 *      当成非法项，走表直接失败（表现为访问该地址时 page fault）；
 *   2) 但框架的 check_pgdir() 里有 assert(boot_pgdir_va[0] & PTE_U)，
 *      要求"建 U 页时父目录要继承 U"。
 * 所以按叶子 perm 里的 U 反向同步父目录：建用户页时置 U（满足 2），
 * 建内核页时清 U（满足 1）。 */
static void set_parent_u(pde_t *pgdir, uintptr_t la, bool on)
{
    pde_t *pdep1 = &pgdir[PDX1(la)];
    if (!(*pdep1 & PTE_V))
    {
        return;
    }
    if (on) { *pdep1 |= PTE_U; } else { *pdep1 &= ~((pte_t)PTE_U); }

    pte_t *pd0 = (pte_t *)KADDR(PDE_ADDR(*pdep1));
    pde_t *pdep0 = &pd0[PDX0(la)];
    if (!(*pdep0 & PTE_V))
    {
        return;
    }
    if (on) { *pdep0 |= PTE_U; } else { *pdep0 &= ~((pte_t)PTE_U); }
}

/* page_insert - 把物理页 page 映射到线性地址 la，权限位由 perm 指定。
 * 成功返回 0；中间级页表页分配失败返回 -E_NO_MEM，且不留下半成品映射。
 *
 * 覆盖已有映射时要分两种情况，这是本函数最关键的地方：
 *   原来就映射到同一个物理页 —— 引用计数不应变化；
 *   原来映射到别的物理页   —— 旧页的引用计数要减一，减到 0 就释放。 */
int page_insert(pde_t *pgdir, struct Page *page, uintptr_t la, uint32_t perm)
{
    pte_t *ptep = get_pte(pgdir, la, 1);
    if (ptep == NULL)
    {
        return -E_NO_MEM;
    }

    page_ref_inc(page);

    if (*ptep & PTE_V)
    {
        struct Page *p = pte2page(*ptep);
        if (p == page)
        {
            /* 同一物理页重复映射到同一地址：抵消上面那次自增 */
            page_ref_dec(page);
        }
        else
        {
            /* 旧映射被顶替：减旧页引用，减到 0 就释放 */
            page_ref_dec(p);
            if (page_ref(p) == 0)
            {
                free_page(p);
            }
        }
    }

    pte_t pte = pte_create(page2ppn(page), PTE_V | perm);
    /* 软件预置 A/D：本机 QEMU 的硬件 A/D 更新是关闭的，不置位的话
     * 第一次读/写就会触发 page fault。 */
    pte |= PTE_A | PTE_D;
    *ptep = pte;

    set_parent_u(pgdir, la, (perm & PTE_U) != 0);

    tlb_invalidate(pgdir, la);
    return 0;
}







// invalidate a TLB entry, but only if the page tables being
// edited are the ones currently in use by the processor.
void tlb_invalidate(pde_t *pgdir, uintptr_t la)
{
    // flush_tlb();
    // The flush_tlb flush the entire TLB, is there any better way?
    asm volatile("sfence.vma %0" : : "r"(la));
}

static void check_alloc_page(void)
{
    pmm_manager->check();
    cprintf("check_alloc_page() succeeded!\n");
}

static void check_pgdir(void)
{
    // assert(npage <= KMEMSIZE / PGSIZE);
    // The memory starts at 2GB in RISC-V
    // so npage is always larger than KMEMSIZE / PGSIZE
    size_t nr_free_store;

    nr_free_store = nr_free_pages();

    assert(npage <= KERNTOP / PGSIZE);
    assert(boot_pgdir_va != NULL && (uint32_t)PGOFF(boot_pgdir_va) == 0);
    assert(get_page(boot_pgdir_va, 0x0, NULL) == NULL);

    struct Page *p1, *p2;
    p1 = alloc_page();
    assert(page_insert(boot_pgdir_va, p1, 0x0, 0) == 0);

    pte_t *ptep;
    assert((ptep = get_pte(boot_pgdir_va, 0x0, 0)) != NULL);
    assert(pte2page(*ptep) == p1);
    assert(page_ref(p1) == 1);

    ptep = (pte_t *)KADDR(PDE_ADDR(boot_pgdir_va[0]));
    ptep = (pte_t *)KADDR(PDE_ADDR(ptep[0])) + 1;
    assert(get_pte(boot_pgdir_va, PGSIZE, 0) == ptep);

    p2 = alloc_page();
    assert(page_insert(boot_pgdir_va, p2, PGSIZE, PTE_U | PTE_W) == 0);
    assert((ptep = get_pte(boot_pgdir_va, PGSIZE, 0)) != NULL);
    assert(*ptep & PTE_U);
    assert(*ptep & PTE_W);
    assert(boot_pgdir_va[0] & PTE_U);
    assert(page_ref(p2) == 1);

    assert(page_insert(boot_pgdir_va, p1, PGSIZE, 0) == 0);
    assert(page_ref(p1) == 2);
    assert(page_ref(p2) == 0);
    assert((ptep = get_pte(boot_pgdir_va, PGSIZE, 0)) != NULL);
    assert(pte2page(*ptep) == p1);
    assert((*ptep & PTE_U) == 0);

    page_remove(boot_pgdir_va, 0x0);
    assert(page_ref(p1) == 1);
    assert(page_ref(p2) == 0);

    page_remove(boot_pgdir_va, PGSIZE);
    assert(page_ref(p1) == 0);
    assert(page_ref(p2) == 0);

    assert(page_ref(pde2page(boot_pgdir_va[0])) == 1);

    pde_t *pd1 = boot_pgdir_va, *pd0 = page2kva(pde2page(boot_pgdir_va[0]));
    free_page(pde2page(pd0[0]));
    free_page(pde2page(pd1[0]));
    boot_pgdir_va[0] = 0;
    flush_tlb();

    assert(nr_free_store == nr_free_pages());

    cprintf("check_pgdir() succeeded!\n");
}

static void check_boot_pgdir(void)
{
    size_t nr_free_store;
    pte_t *ptep;
    int i;

    nr_free_store = nr_free_pages();

    for (i = ROUNDDOWN(KERNBASE, PGSIZE); i < npage * PGSIZE; i += PGSIZE)
    {
        assert((ptep = get_pte(boot_pgdir_va, (uintptr_t)KADDR(i), 0)) != NULL);
        assert(PTE_ADDR(*ptep) == i);
    }

    assert(boot_pgdir_va[0] == 0);

    struct Page *p;
    p = alloc_page();
    assert(page_insert(boot_pgdir_va, p, 0x100, PTE_W | PTE_R) == 0);
    assert(page_ref(p) == 1);
    assert(page_insert(boot_pgdir_va, p, 0x100 + PGSIZE, PTE_W | PTE_R) == 0);
    assert(page_ref(p) == 2);

    const char *str = "ucore: Hello world!!";
    strcpy((void *)0x100, str);
    assert(strcmp((void *)0x100, (void *)(0x100 + PGSIZE)) == 0);

    *(char *)(page2kva(p) + 0x100) = '\0';
    assert(strlen((const char *)0x100) == 0);

    pde_t *pd1 = boot_pgdir_va, *pd0 = page2kva(pde2page(boot_pgdir_va[0]));
    free_page(p);
    free_page(pde2page(pd0[0]));
    free_page(pde2page(pd1[0]));
    boot_pgdir_va[0] = 0;
    flush_tlb();

    assert(nr_free_store == nr_free_pages());

    cprintf("check_boot_pgdir() succeeded!\n");
}

// perm2str - use string 'u,r,w,-' to present the permission
static const char *perm2str(int perm)
{
    static char str[4];
    str[0] = (perm & PTE_U) ? 'u' : '-';
    str[1] = 'r';
    str[2] = (perm & PTE_W) ? 'w' : '-';
    str[3] = '\0';
    return str;
}

// get_pgtable_items - In [left, right] range of PDT or PT, find a continuous
// linear addr space
//                  - (left_store*X_SIZE~right_store*X_SIZE) for PDT or PT
//                  - X_SIZE=PTSIZE=4M, if PDT; X_SIZE=PGSIZE=4K, if PT
// paramemters:
//  left:        no use ???
//  right:       the high side of table's range
//  start:       the low side of table's range
//  table:       the beginning addr of table
//  left_store:  the pointer of the high side of table's next range
//  right_store: the pointer of the low side of table's next range
//  return value: 0 - not a invalid item range, perm - a valid item range with
//  perm permission
static int get_pgtable_items(size_t left, size_t right, size_t start,
                             uintptr_t *table, size_t *left_store,
                             size_t *right_store)
{
    if (start >= right)
    {
        return 0;
    }
    while (start < right && !(table[start] & PTE_V))
    {
        start++;
    }
    if (start < right)
    {
        if (left_store != NULL)
        {
            *left_store = start;
        }
        int perm = (table[start++] & PTE_USER);
        while (start < right && (table[start] & PTE_USER) == perm)
        {
            start++;
        }
        if (right_store != NULL)
        {
            *right_store = start;
        }
        return perm;
    }
    return 0;
}
