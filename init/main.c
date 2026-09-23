#include <common.h>
#include <asm.h>
#include <os/kernel.h>
#include <os/task.h>
#include <os/string.h>
#include <os/loader.h>
#include <type.h>

#define VERSION_BUF 50

int version = 2; // version must between 0 and 9
char buf[VERSION_BUF];

// Task info array
task_info_t tasks[TASK_MAXNUM];
unsigned int tasknum;
uint32_t app_base_sector;

static int bss_check(void)
{
    for (int i = 0; i < VERSION_BUF; ++i)
    {
        if (buf[i] != 0)
        {
            return 0;
        }
    }
    return 1;
}

static void init_jmptab(void)
{
    volatile long (*(*jmptab))() = (volatile long (*(*))())KERNEL_JMPTAB_BASE;

    jmptab[CONSOLE_PUTSTR]  = (long (*)())port_write;
    jmptab[CONSOLE_PUTCHAR] = (long (*)())port_write_ch;
    jmptab[CONSOLE_GETCHAR] = (long (*)())port_read_ch;
    jmptab[SD_READ]         = (long (*)())sd_read;
}

static int init_task_info(const task_info_t *boot_tasks,
                          unsigned long boot_tasknum,
                          unsigned long boot_app_base)
{
    const uintptr_t buffer_start = 0x50400000;
    const uintptr_t buffer_end = buffer_start + 3 * SECTOR_SIZE;
    uintptr_t table_addr = (uintptr_t)boot_tasks;

    // 必须先检查数量，之后才能计算复制长度
    if (boot_tasknum > TASK_MAXNUM) {
        bios_putstr("Invalid task count.\n\r");
        return 0;
    }

    // 有效表地址应落在暂存区的第一个扇区内
    if (table_addr < buffer_start ||
        table_addr >= buffer_start + SECTOR_SIZE) {
        bios_putstr("Invalid App Info address.\n\r");
        return 0;
    }

    uint32_t info_size =
        (uint32_t)boot_tasknum * sizeof(task_info_t);

    // 地址范围检查通过后，再做减法检查容量
    if (info_size > buffer_end - table_addr) {
        bios_putstr("App Info is too large.\n\r");
        return 0;
    }

    // head.S 已完成 BSS 清零，现在可以写入 tasks[]
    // 使用字节复制，不要求 boot_tasks 自然对齐
    memcpy((uint8_t *)tasks,
           (const uint8_t *)boot_tasks,
           info_size);

    tasknum = (unsigned int)boot_tasknum;
    app_base_sector = (uint32_t)boot_app_base;

    return 1;
}

/************************************************************/
/* Do not touch this comment. Reserved for future projects. */
/************************************************************/

int main(const task_info_t *boot_tasks,unsigned long boot_tasknum,unsigned long boot_app_base)
{
    // Check whether .bss section is set to zero
    int check = bss_check();

    // Init jump table provided by kernel and bios(ΦωΦ)
    init_jmptab();

    // Init task information (〃'▽'〃)
    init_task_info(boot_tasks,boot_tasknum,boot_app_base);

    // Output 'Hello OS!', bss check result and OS version
    char output_str[] = "bss check: _ version: _\n\r";
    char output_val[2] = {0};
    int i, output_val_pos = 0;

    output_val[0] = check ? 't' : 'f';
    output_val[1] = version + '0';
    for (i = 0; i < sizeof(output_str); ++i)
    {
        buf[i] = output_str[i];
        if (buf[i] == '_')
        {
            buf[i] = output_val[output_val_pos++];
        }
    }

    bios_putstr("Hello OS!\n\r");
    bios_putstr(buf);
    char taskname[32];
    unsigned int name_len =0;
    int invalid=0;
    
    while (tasknum>0 && tasknum <= TASK_MAXNUM)
    {
        int ch=bios_getchar();
        if (ch==-1){
            continue;
        }
        
        if (ch=='\n'||ch=='\r'){
            bios_putstr("\n\r");
            if (invalid){
                bios_putstr("Invalid application name.\n\r");
            }
            else if (name_len>0) {
                taskname[name_len]='\0';
                uint64_t entry = load_task_img(taskname);
                if (entry!=0){
                    void(*app_entry)(void)=(void(*)(void))entry;
                    app_entry();
                }
                else{
                    bios_putstr("Application not found or could not be loaded.\n\r");
                }
            }
            name_len=0;
            invalid=0;
            
        }
        else if(ch>=32&&ch <=126) {
            if (!invalid){
                if (name_len<sizeof(taskname)-1){
                    taskname[name_len++]=(char)ch;
                    bios_putchar(ch);
                }
                else{
                    invalid=1;
                }
            }
        }
        else if (ch == '\b' || ch == 127) {
            if (!invalid && name_len > 0) {
                name_len--;
                bios_putstr("\b \b");
            }
        }
        else{
            invalid=1;
        }
    }

    // TODO: Load tasks by either task id [p1-task3] or task name [p1-task4],
    //   and then execute them.
    

    // Infinite while loop, where CPU stays in a low-power state (QAQQQQQQQQQQQ)
    while (1)
    {
        asm volatile("wfi");
    }

    return 0;
}
