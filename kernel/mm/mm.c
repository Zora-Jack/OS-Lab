#include <os/mm.h>

static ptr_t kernMemCurr = FREEMEM_KERNEL;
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
    ptr_t ret = ROUND(kernMemCurr, PAGE_SIZE);
    kernMemCurr = ret + numPage * PAGE_SIZE;
    return ret;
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