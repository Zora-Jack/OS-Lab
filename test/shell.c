/* * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * *  * * * * * * * * * * *
 *            Copyright (C) 2018 Institute of Computing Technology, CAS
 *               Author : Han Shukai (email : hanshukai@ict.ac.cn)
 * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * *  * * * * * * * * * * *
 *                  The shell acts as a task running in user mode.
 *       The main function is to make system calls through the user's output.
 * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * *  * * * * * * * * * * *
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this
 * software and associated documentation files (the "Software"), to deal in the Software
 * without restriction, including without limitation the rights to use, copy, modify,
 * merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit
 * persons to whom the Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 *
 * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * *  * * * * * * * * * * */

#include <stdio.h>
#include <stdint.h>
#include <unistd.h>
#include <string.h>
#include <ctype.h>

#define SHELL_BEGIN 20
#define MAX_BUFFER 256

static void handle_ps(void){
    sys_ps();
}
static void handle_clear(void){
    sys_clear();
    sys_move_cursor(0,SHELL_BEGIN);
    printf("------------------- COMMAND -------------------\n");
}

int main(void)
{
    sys_move_cursor(0, SHELL_BEGIN);
    printf("------------------- COMMAND -------------------\n");
    printf("> root@UCAS_OS: ");
    char buffer[MAX_BUFFER]={0};
    int len=0;
    while (1)
    {
        // TODO [P3-task1]: call syscall to read UART port
        while (1) {
            int ch = sys_getchar();

            if (ch == -1) {
                continue;
            }

            if (ch == '\n' || ch == '\r') {
                printf("\n");
                break;
            }
            else if (ch == '\b' || ch == 127) {
                if (len > 0) {
                    buffer[--len] = '\0';
                    printf("\b");
                }
            }
            else if (ch >= 32 && ch <= 126) {
                if (len < MAX_BUFFER - 1) {
                    buffer[len++] = ch;
                    buffer[len] = '\0';
                    printf("%c", ch);
                }
            }
        }
        
        
        // TODO [P3-task1]: parse input
        // note: backspace maybe 8('\b') or 127(delete)

        // TODO [P3-task1]: ps, exec, kill, clear    
        if (len>0){
            if (strcmp(buffer,"ps")==0){
                handle_ps();
            }
            else if (strcmp(buffer,"clear")==0){
                handle_clear();
            }
            else{
                printf("Unknown command\n");
            }
        }
        /************************************************************/
        /* Do not touch this comment. Reserved for future projects. */
        /************************************************************/   
        len=0;
        buffer[0]='\0';
        printf("> root@UCAS_OS: "); 
    }

    return 0;
}
