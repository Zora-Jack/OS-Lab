#include <screen.h>
#include <printk.h>
#include <os/string.h>
#include <os/sched.h>
#include <os/irq.h>
#include <os/kernel.h>
#include <os/lock.h>

#define SCREEN_WIDTH    80
#define SCREEN_HEIGHT   50
/* Keep the separator aligned with SHELL_BEGIN in test/shell.c. */
#define SHELL_SEPARATOR_ROW 20
#define SHELL_TOP (SHELL_SEPARATOR_ROW + 1)
#define SCREEN_LOC(x, y) ((y) * SCREEN_WIDTH + (x))

/* screen buffer */
static spin_lock_t screen_lock = {.status=UNLOCKED};
static char new_screen[SCREEN_HEIGHT*SCREEN_WIDTH]={0};
static char old_screen[SCREEN_HEIGHT*SCREEN_WIDTH]={0};
static void screen_reflush_locked(void);
static void screen_clear_locked(void);
static void screen_write_ch_locked(char ch);
/* cursor position */
/* Caller must hold screen_lock. */
static void vt100_move_cursor(int x, int y)
{
    // \033[y;xH
    printv("%c[%d;%dH", 27, y, x);
}

/* clear screen */
/* Caller must hold screen_lock. */
static void vt100_clear()
{
    // \033[2J
    printv("%c[2J", 27);
}

/* hidden cursor */
/* Caller must hold screen_lock. */
static void vt100_hidden_cursor()
{
    // \033[?25l
    printv("%c[?25l", 27);
}

/* Move only the shell contents; old_screen still describes the terminal. */
/* Caller must hold screen_lock. */
static void screen_scroll_shell(void)
{
    for (int y = SHELL_TOP; y < SCREEN_HEIGHT - 1; y++) {
        for (int x = 0; x < SCREEN_WIDTH; x++) {
            new_screen[SCREEN_LOC(x, y)] =
                new_screen[SCREEN_LOC(x, y + 1)];
        }
    }
    for (int x = 0; x < SCREEN_WIDTH; x++) {
        new_screen[SCREEN_LOC(x, SCREEN_HEIGHT - 1)] = ' ';
    }
}

/* Explicit newlines and automatic wrapping use the same boundaries. */
/* Caller must hold screen_lock. */
static void screen_newline(void)
{
    current_thread->process->cursor_x = 0;
    if (current_thread->process->cursor_y >= SHELL_TOP) {
        if (current_thread->process->cursor_y == SCREEN_HEIGHT - 1) {
            screen_scroll_shell();
        } else {
            current_thread->process->cursor_y++;
        }
    } else if (current_thread->process->cursor_y == SHELL_SEPARATOR_ROW) {
        current_thread->process->cursor_y = SHELL_TOP;
    } else if (current_thread->process->cursor_y < SHELL_SEPARATOR_ROW - 1) {
        current_thread->process->cursor_y++;
    }
}

/* write a char */
/* Caller must hold screen_lock. */
void screen_write_ch_locked(char ch)
{
    /* Never use an out-of-range PCB cursor to index the screen buffer. */
    if (current_thread->process->cursor_x < 0)
        current_thread->process->cursor_x = 0;
    else if (current_thread->process->cursor_x >= SCREEN_WIDTH)
        current_thread->process->cursor_x = SCREEN_WIDTH - 1;
    if (current_thread->process->cursor_y < 0)
        current_thread->process->cursor_y = 0;
    else if (current_thread->process->cursor_y >= SCREEN_HEIGHT)
        current_thread->process->cursor_y = SCREEN_HEIGHT - 1;

    if (ch == '\n') {
        screen_newline();
    } else if (ch == '\r') {
        current_thread->process->cursor_x = 0;
    } else if (ch == '\b' || ch == '\177') {
        // TODO: [P3] support backspace here
        if (current_thread->process->cursor_x > 0) {
            current_thread->process->cursor_x--;
        } else if (current_thread->process->cursor_y > SHELL_TOP) {
            current_thread->process->cursor_y--;
            current_thread->process->cursor_x = SCREEN_WIDTH - 1;
        } else {
            return;
        }
        new_screen[SCREEN_LOC(current_thread->process->cursor_x,
                              current_thread->process->cursor_y)] = ' ';
    } else {
        new_screen[SCREEN_LOC(current_thread->process->cursor_x,
                              current_thread->process->cursor_y)] = ch;
        if (++current_thread->process->cursor_x >= SCREEN_WIDTH) {
            screen_newline();
        }
    }
}



void init_screen(void)
{
    spin_lock_acquire(&screen_lock);
    vt100_hidden_cursor();
    screen_clear_locked();
    spin_lock_release(&screen_lock);
}

/* Caller must hold screen_lock. */
void screen_clear_locked(void)
{
    int i, j;
	vt100_clear();
    for (i = 0; i < SCREEN_HEIGHT; i++)
    {
        for (j = 0; j < SCREEN_WIDTH; j++)
        {
            new_screen[SCREEN_LOC(j, i)] = ' ';
			old_screen[SCREEN_LOC(j, i)] = ' ';
        }
    }
    current_thread->process->cursor_x = 0;
    current_thread->process->cursor_y = 0;
    screen_reflush_locked();
}

void screen_clear(void){
    spin_lock_acquire(&screen_lock);
    screen_clear_locked();
    spin_lock_release(&screen_lock);
}

void screen_move_cursor(int x, int y)
{
    spin_lock_acquire(&screen_lock);
    if (x >= SCREEN_WIDTH)
        x = SCREEN_WIDTH - 1;
    else if (x < 0)
        x = 0;
    if (y >= SCREEN_HEIGHT)
        y = SCREEN_HEIGHT - 1;
    else if (y < 0)
        y = 0;
    current_thread->process->cursor_x = x;
    current_thread->process->cursor_y = y;
    vt100_move_cursor(x + 1, y + 1);
    spin_lock_release(&screen_lock);
}



void screen_write(char *buff)
{
    spin_lock_acquire(&screen_lock);
    int i = 0;
    int l = strlen(buff);

    for (i = 0; i < l; i++)
    {
        screen_write_ch_locked(buff[i]);
    }
    spin_lock_release(&screen_lock);
}

/*
 * This function is used to print the serial port when the clock
 * interrupt is triggered. However, we need to pay attention to
 * the fact that in order to speed up printing, we only refresh
 * the characters that have been modified since this time.
 */
/* Caller must hold screen_lock. */
void screen_reflush_locked(void)
{
    int i, j;

    /* here to reflush screen buffer to serial port */
    for (i = 0; i < SCREEN_HEIGHT; i++)
    {
        for (j = 0; j < SCREEN_WIDTH; j++)
        {
            /* We only print the data of the modified location. */
            if (new_screen[SCREEN_LOC(j, i)] != old_screen[SCREEN_LOC(j, i)])
            {
                vt100_move_cursor(j + 1, i + 1);
                bios_putchar(new_screen[SCREEN_LOC(j, i)]);
                old_screen[SCREEN_LOC(j, i)] = new_screen[SCREEN_LOC(j, i)];
            }
        }
    }

    /* recover cursor position */
    vt100_move_cursor(current_thread->process->cursor_x + 1, current_thread->process->cursor_y + 1);
}

void screen_reflush(void){
    spin_lock_acquire(&screen_lock);
    screen_reflush_locked();
    spin_lock_release(&screen_lock);
}