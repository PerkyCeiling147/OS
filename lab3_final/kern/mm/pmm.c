#include <default_pmm.h>
#include <best_fit_pmm.h>
#include <defs.h>
#include <error.h>
#include <memlayout.h>
#include <mmu.h>
#include <pmm.h>
#include <sbi.h>
#include <stdio.h>
#include <string.h>
#include <../sync/sync.h>
#include <riscv.h>
#include <dtb.h>

// virtual address of physical page array
struct Page *pages;
// amount of physical memory (in pages)
size_t npage = 0;
// the kernel image is mapped at VA=KERNBASE and PA=info.base
uint64_t va_pa_offset;
// memory starts at 0x80000000 in RISC-V
// DRAM_BASE defined in riscv.h as 0x80000000
const size_t nbase = DRAM_BASE / PGSIZE;

// virtual address of boot-time page directory
uintptr_t *satp_virtual = NULL;
// physical address of boot-time page directory
uintptr_t satp_physical;

// physical memory management
const struct pmm_manager *pmm_manager;


static void check_alloc_page(void);
static void page_init(void);

// init_pmm_manager - initialize a pmm_manager instance
static void init_pmm_manager(void) {
    pmm_manager = &default_pmm_manager;
    cprintf("memory management: %s\n", pmm_manager->name);
    pmm_manager->init();
}

// init_memmap - call pmm->init_memmap to build Page struct for free memory
static void init_memmap(struct Page *base, size_t n) {
    pmm_manager->init_memmap(base, n);
}

// alloc_pages - call pmm->alloc_pages to allocate a continuous n*PAGESIZE
// memory
struct Page *alloc_pages(size_t n) {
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
void free_pages(struct Page *base, size_t n) {
    bool intr_flag;
    local_intr_save(intr_flag);
    {
        pmm_manager->free_pages(base, n);
    }
    local_intr_restore(intr_flag);
}

// nr_free_pages - call pmm->nr_free_pages to get the size (nr*PAGESIZE)
// of current free memory
size_t nr_free_pages(void) {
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
 * 并把 OpenSBI、内核镜像、描述符数组自身之外的完整空闲页交给当前 pmm_manager。
 *
 * 这里有四种"地址"，不要混：
 *   虚拟地址 VA ：C 指针里存的值，>= KERNBASE
 *   物理地址 PA ：VA - va_pa_offset，设备树/硬件用它
 *   物理页号 PPN：PA >> PGSHIFT，页在 RAM 里的下标
 *   Page 描述符 ：pages[PPN(pa) - nbase]，一个物理页对应一个 struct Page
 */
static void
page_init(void) {
    /* PADDR() / pa2page() 都建立在 va_pa_offset 之上，必须先设好它 */
    va_pa_offset = PHYSICAL_MEMORY_OFFSET;

    /* (1) 设备树给出的物理内存范围，base / size 都是物理地址 */
    uint64_t mem_base = get_memory_base();
    uint64_t mem_size = get_memory_size();
    if (mem_base == 0 || mem_size == 0) {
        panic("page_init: dtb reported no usable memory (base=0x%lx, size=0x%lx)",
              mem_base, mem_size);
    }
    uint64_t mem_end = mem_base + mem_size;
    cprintf("phys memory: [0x%016lx, 0x%016lx), size = 0x%016lx\n",
            mem_base, mem_end, mem_size);

    /* (2) npage 是内存末端的页号；描述符需要覆盖 [nbase, npage) 的每一页 */
    npage = PPN(mem_end);
    /* nbase 是 DRAM 起始页号，npage 必须比它大，否则 npage - nbase
     * 会在 size_t 上下溢成天文数字，描述符循环就会写到数组外面去。 */
    if (npage <= nbase) {
        panic("page_init: no manageable physical pages (npage=%lu, nbase=%lu)",
              (unsigned long)npage, (unsigned long)nbase);
    }
    size_t nr_pages = npage - nbase;
    cprintf("page_init: npage = %lu, nbase = %lu, descriptors = %lu\n",
            (unsigned long)npage, (unsigned long)nbase,
            (unsigned long)nr_pages);

    /* (3) end 是链接符号，标记内核镜像末尾，它是虚拟地址；
     *     PADDR(end) 才是对应的物理地址。va_pa_offset 是页对齐的，
     *     所以"VA 向上取整到页"与"PA 向上取整到页"等价。 */
    extern char end[];
    uintptr_t end_va = (uintptr_t)end;
    uintptr_t end_pa = PADDR(end_va);

    pages = (struct Page *)ROUNDUP(end_va, PGSIZE);  /* 数组起点，虚拟地址 */
    uintptr_t pages_pa = PADDR((uintptr_t)pages);    /* 数组起点，物理地址 */
    uintptr_t desc_pa_end = pages_pa + nr_pages * sizeof(struct Page);

    /* (4) 先把 [nbase, npage) 全部置为 reserved：flags 只留 PG_reserved、
     *     ref = 0、property = 0。init_memmap() 只会把真正交给它的那一段
     *     解除保留，所以 OpenSBI、内核镜像、描述符数组自身之后仍然是保留态。 */
    for (size_t i = 0; i < nr_pages; i++) {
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

    if (free_end_pa > free_start_pa) {
        /* pa2page(pa) == &pages[PPN(pa) - nbase]，即第一个空闲页的描述符；
         * 长度按页计数。没有可用完整页时不得调用 init_memmap()。 */
        init_memmap(pa2page(free_start_pa), (free_end_pa - free_start_pa) / PGSIZE);
        cprintf("page_init: free memory [0x%016lx, 0x%016lx), %lu pages\n",
                (unsigned long)free_start_pa, (unsigned long)free_end_pa,
                (unsigned long)((free_end_pa - free_start_pa) / PGSIZE));
    } else {
        cprintf("page_init: no free memory left after the kernel image\n");
    }
}

/* pmm_init - initialize the physical memory management */
void pmm_init(void) {
    // We need to alloc/free the physical memory (granularity is 4KB or other size).
    // So a framework of physical memory manager (struct pmm_manager)is defined in pmm.h
    // First we should init a physical memory manager(pmm) based on the framework.
    // Then pmm can alloc/free the physical memory.
    // Now the first_fit/best_fit/worst_fit/buddy_system pmm are available.
    init_pmm_manager();

    // detect physical memory space, reserve already used memory,
    // then use pmm->init_memmap to create free page list
    page_init();

    // use pmm->check to verify the correctness of the alloc/free function in a pmm
    check_alloc_page();

    extern char boot_page_table_sv39[];
    satp_virtual = (pte_t*)boot_page_table_sv39;
    satp_physical = PADDR(satp_virtual);
    cprintf("satp virtual address: 0x%016lx\nsatp physical address: 0x%016lx\n", satp_virtual, satp_physical);
}

static void check_alloc_page(void) {
    pmm_manager->check();
    cprintf("check_alloc_page() succeeded!\n");
}
