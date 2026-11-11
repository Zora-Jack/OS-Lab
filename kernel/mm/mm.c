#include <os/mm.h>

// NOTE: A/C-core
static ptr_t kernMemCurr = FREEMEM_KERNEL;

ptr_t allocPage(int numPage)
{
    // align PAGE_SIZE
    ptr_t ret = ROUND(kernMemCurr, PAGE_SIZE);
    kernMemCurr = ret + numPage * PAGE_SIZE;
    return ret;
}

// NOTE: Only need for S-core to alloc 2MB large page
#ifdef S_CORE
static ptr_t largePageMemCurr = LARGE_PAGE_FREEMEM;
ptr_t allocLargePage(int numPage)
{
    // align LARGE_PAGE_SIZE
    ptr_t ret = ROUND(largePageMemCurr, LARGE_PAGE_SIZE);
    largePageMemCurr = ret + numPage * LARGE_PAGE_SIZE;
    return ret;    
}
#endif

void freePage(ptr_t baseAddr)
{
    // TODO [P4-task1] (design you 'freePage' here if you need):
}

void *kmalloc(size_t size)
{
    // TODO [P4-task1] (design you 'kmalloc' here if you need):
}


/* this is used for mapping kernel virtual address into user page table */
void share_pgtable(uintptr_t dest_pgdir, uintptr_t src_pgdir)
{
    // TODO [P4-task1] share_pgtable:
}

/* allocate physical page for `va`, mapping it into `pgdir`,
   return the kernel virtual address for the page
   */
uintptr_t alloc_page_helper(uintptr_t va, uintptr_t pgdir)
{
    // TODO [P4-task1] alloc_page_helper:
}

uintptr_t shm_page_get(int key)
{
    // TODO [P4-task4] shm_page_get:
}

void shm_page_dt(uintptr_t addr)
{
    // TODO [P4-task4] shm_page_dt:
}

static ptr_t userMemCurr = FREEMEM_USER;

typedef struct free_page
{
    struct free_page *next;
}free_page_t;


static free_page_t *kernel_free_list = NULL;
static free_page_t *user_free_list = NULL;
ptr_t allocKernelPage(int numPage)
{
    // align PAGE_SIZE
    if (numPage==1 && kernel_free_list!=NULL){
        free_page_t *page=kernel_free_list;
        kernel_free_list=page->next;
        return (ptr_t)page;
    }
    return allocPage(numPage);
}

ptr_t allocUserPage(int numPage)
{
    // align PAGE_SIZE
    if (numPage==1 && user_free_list!=NULL){
        free_page_t *page=user_free_list;
        user_free_list=page->next;
        return (ptr_t)page;
    }
    ptr_t ret = ROUND(userMemCurr, PAGE_SIZE);
    userMemCurr = ret + numPage * PAGE_SIZE;
    return ret;
}

void freeKernelPage(ptr_t base){
    free_page_t *page = (free_page_t *)base;
    page->next=kernel_free_list;
    kernel_free_list=page;

}

void freeUserPage(ptr_t base){
    free_page_t *page = (free_page_t *)base;
    page->next=user_free_list;
    user_free_list=page;
}
