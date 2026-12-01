#include <os/ioremap.h>
#include <os/mm.h>
#include <pgtable.h>
#include <type.h>

// maybe you can map it to IO_ADDR_START ?
static uintptr_t io_base = IO_ADDR_START;

void *ioremap(unsigned long phys_addr, unsigned long size)
{
    uintptr_t base = io_base;
    uintptr_t page_pa = ROUNDDOWN(phys_addr, PAGE_SIZE);
    uintptr_t offset = phys_addr - page_pa;
    uintptr_t remaining = IO_ADDR_START + IO_ADDR_SIZE - base;
    if (size == 0 || offset >= remaining || size > remaining - offset)
        return NULL;

    // A leaf PTE must be able to represent the last physical page as well.
    uintptr_t max_pa = (PTE_PFN_MASK << NORMAL_PAGE_SHIFT) | (PAGE_SIZE - 1);
    if (phys_addr > max_pa || size - 1 > max_pa - phys_addr)
        return NULL;

    uintptr_t length = ROUND(offset + size, PAGE_SIZE);
    uintptr_t mapped = 0;
    while (mapped < length) {
        if (!map_io_page(base + mapped, page_pa + mapped)) {
            // Only the prefix [base, base + mapped) belongs to this call.
            while (mapped > 0) {
                mapped -= PAGE_SIZE;
                unmap_io_page(base + mapped);
            }
            local_flush_tlb_all();
            return NULL;
        }
        mapped += PAGE_SIZE;
    }

    local_flush_tlb_all();
    io_base = base + length;
    return (void *)(base + offset);
}

void iounmap(void *io_addr)
{
    // TODO: [p5-task1] a very naive iounmap() is OK
    // maybe no one would call this function?
}
