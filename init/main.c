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

static void init_task_info(void)
{
    // TODO: [p1-task4] Init 'tasks' array via reading app-info sector
    // NOTE: You need to get some related arguments from bootblock first
    volatile unsigned char *meta = (volatile unsigned char *)0x502001f6;

    uint32_t app_info_offset = (uint32_t) meta[0]|
                                ((uint32_t) meta[1]<<8)|
                                ((uint32_t) meta[2]<<16)|
                                ((uint32_t) meta[3]<<24);

    volatile unsigned char *base_meta = (volatile unsigned char *)0x502001f2;

    app_base_sector = (uint32_t) base_meta[0]|
                                ((uint32_t) base_meta[1]<<8)|
                                ((uint32_t) base_meta[2]<<16)|
                                ((uint32_t) base_meta[3]<<24);
    
    tasknum = (unsigned int) meta[4]|((unsigned int)meta[5]<<8);
    uint32_t info_size=tasknum*sizeof(task_info_t);
    uint32_t start_sector=app_info_offset/SECTOR_SIZE;
    uint32_t offset_in_sector=app_info_offset%SECTOR_SIZE;
    uint32_t sector_count=NBYTES2SEC(offset_in_sector+info_size);

    static uint8_t info_buffer[NBYTES2SEC(TASK_MAXNUM*sizeof(task_info_t)+SECTOR_SIZE-1)*SECTOR_SIZE]__attribute__((aligned(512)));

    bios_sd_read((unsigned)(uintptr_t)info_buffer,sector_count,start_sector);
    memcpy((uint8_t*)tasks,info_buffer+offset_in_sector,info_size);

}

/************************************************************/
/* Do not touch this comment. Reserved for future projects. */
/************************************************************/

int main(void)
{
    // Check whether .bss section is set to zero
    int check = bss_check();

    // Init jump table provided by kernel and bios(ΦωΦ)
    init_jmptab();

    // Init task information (〃'▽'〃)
    init_task_info();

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
