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
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <ctype.h>

#define SHELL_BEGIN 20
#define MAX_BUFFER 256
#define MAX_TOKENS 20
#define EXEC_MAX_ARGC 16

typedef void(*command_handler_t)(int token_count,char *tokens[]);

typedef struct{
    const char *name;
    command_handler_t handler;
}command_t;

static void handle_ps(int token_count, char *tokens[]);
static void handle_clear(int token_count, char *tokens[]);
static void handle_exec(int token_count, char *tokens[]);
static void handle_kill(int token_count, char *tokens[]);
static void handle_taskset(int token_count,char *tokens[]);
static void handle_mkfs(int token_count,char *tokens[]);
static void handle_statfs(int token_count,char *tokens[]);
static void handle_cd(int token_count,char *tokens[]);
static void handle_mkdir(int token_count,char *tokens[]);
static void handle_rmdir(int token_count,char *tokens[]);
static void handle_ls(int token_count,char *tokens[]);
static void handle_cat(int token_count,char *tokens[]);
static void handle_echo(int token_count, char *tokens[]);
static void handle_touch(int token_count,char *tokens[]);
static void handle_ln(int token_count,char *tokens[]);
static void handle_rm(int token_count,char *tokens[]);

static void handle_bam(int argc, char **argv)
{
    if (argc != 2 || (strcmp(argv[1], "on") && strcmp(argv[1], "off"))) {
        printf("Usage: bam on|off\n");
        return;
    }
    int enable = !strcmp(argv[1], "on");
    if (sys_net_bam(enable) < 0)
        printf("BAM update failed\n");
    else
        printf("BAM=%s\n", enable ? "ON" : "OFF");
}

static const command_t commands[] = {
    {"bam", handle_bam},
    {"ps",    handle_ps},
    {"clear", handle_clear},
    {"exec",  handle_exec},
    {"kill",  handle_kill},
    {"taskset",handle_taskset},
    {"mkfs",handle_mkfs},
    {"statfs",handle_statfs},
    {"cd",handle_cd},
    {"mkdir",handle_mkdir},
    {"rmdir",handle_rmdir},
    {"ls",handle_ls},
    {"touch",handle_touch},
    {"cat",handle_cat},
    {"echo",handle_echo},
    {"ln",handle_ln},
    {"rm",handle_rm}
};

#define COMMAND_COUNT (sizeof(commands)/sizeof(commands[0]))

static void handle_command(char *line)
{
    char *tokens[MAX_TOKENS];
    int token_count = 0;
    int pos = 0;

    /* 分词，填写 tokens 和 token_count。 */
    while (line[pos]!='\0'){
        while (line[pos]==' '){
            pos++;
        }
        if (line[pos]=='\0')
        {
            break;
        }
        if (token_count>=MAX_TOKENS){
            printf("Too many tokens\n");
            return;
        }
        tokens[token_count++] = &line[pos];

        while(line[pos]!='\0' && line[pos]!=' '){
            pos++;
        }

        if(line[pos]!='\0'){
            line[pos]='\0';
            pos++;
        }
    }
    if (token_count==0){
        return;
    }
    
    for (size_t i = 0; i < COMMAND_COUNT; i++) {
        if (strcmp(tokens[0], commands[i].name) == 0) {
            commands[i].handler(token_count, tokens);
            return;
        }
    }

    printf("Unknown command\n");
}

static void handle_ps(int token_count,char *tokens[]){
    (void)tokens;
    if (token_count !=1){
        printf("Usage:ps\n");
        return;
    }
    sys_ps();
}

static void handle_clear(int token_count, char *tokens[])
{
    (void)tokens;

    if (token_count != 1) {
        printf("Usage: clear\n");
        return;
    }

    sys_clear();
    sys_move_cursor(0, SHELL_BEGIN);
    printf("------------------- COMMAND -------------------\n");
}

static void handle_exec(int token_count, char *tokens[])
{
    int background = 0;

    /* 末尾独立的 & 表示后台运行。 */
    if (token_count > 1 &&
        strcmp(tokens[token_count - 1], "&") == 0) {
        background = 1;
        token_count--;
    }

    if (token_count < 2) {
        printf("Usage: exec <name> [args...] [&]\n");
        return;
    }

    /* 跳过 shell 命令名 "exec"，保留程序名。 */
    int argc = token_count - 1;
    char **argv = &tokens[1];

    if (argc > EXEC_MAX_ARGC) {
        printf("Too many arguments\n");
        return;
    }

    pid_t pid = sys_exec(argv[0], argc, argv);

    if (pid == 0) {
        printf("Failed to start task: %s\n", argv[0]);
        return;
    }

    if (!background) {
        sys_waitpid(pid);
    }
}

static void handle_kill(int token_count, char *tokens[]){
    if (token_count != 2) {
        printf("Usage: kill <pid>\n");
        return;
    }
    pid_t pid = atoi(tokens[1]);

    if (pid <= 0) {
        printf("Invalid PID\n");
        return;
    }

    if (sys_kill(pid) == 0) {
        printf("No such process: %d\n", pid);
    }
}
static void handle_taskset(int token_count, char *tokens[]){
    if (token_count<2){
        printf("Usage: taskset <mask> <name> [args...]\n");
        return;
    }
    uint32_t mask;
    if (strcmp(tokens[1],"-p")==0){
        if (token_count!=4){
            printf("Usage: taskset -p <mask> <pid>\n");
            return;
        }
        pid_t pid = atoi(tokens[3]);
        mask=(uint32_t)atoi(tokens[2]);
        int ret=sys_set_affinity(pid,mask);
        if (ret!=1){
            printf("Failed to set pid %d\n",pid);
        }
    }
    else{
        if (token_count<3){
            printf("Usage: taskset <mask> <name> [args...]\n");
            return;
        }
        mask = atoi(tokens[1]);
        int argc = token_count-2;
        char **argv = &tokens[2];
        pid_t pid = sys_exec_affinity(argv[0],argc,argv,mask);
        if (pid==0){
            printf("Failed to start task: %s\n", argv[0]);
        }
    }

}

static void handle_mkfs(int token_count, char *tokens[]){
    (void)tokens;//消除未使用参数警告
    if (token_count != 1){
        printf("Usage: mkfs\n");
        return;
    }
    int ret = sys_mkfs();
    if (ret < 0){
        printf("mkfs failed\n");
    }
}

static void handle_statfs(int token_count, char *tokens[]){
    int ret;
    if (token_count == 1) {
        ret = sys_statfs();
#ifdef HAVE_SYS_CACHE_CONTROL
        /* Keep the portable syscall output short enough for two snapshots. */
        if (ret == 0) ret = sys_cache_stats(0);
    } else if (token_count == 2 && strcmp(tokens[1], "-c") == 0) {
        ret = sys_cache_stats(0);
    } else if (token_count == 2 && strcmp(tokens[1], "-r") == 0) {
        ret = sys_cache_stats(1);
        if (ret == 0) {
            printf("Cache statistics reset. Cached pages retained.\n");
        }
    } else if (token_count == 2 && strcmp(tokens[1], "-s") == 0) {
        ret = sys_cache_sync();
#endif
    } else {
#ifdef HAVE_SYS_CACHE_CONTROL
        printf("Usage: statfs [-c (counters) | -r (reset counters) | -s (sync)]\n");
#else
        printf("Usage: statfs\n");
#endif
        return;
    }
    if (ret < 0){
        printf("statfs failed\n");
    }
}

static void handle_cd(int token_count, char *tokens[]){
    (void)tokens;
    if (token_count != 2){
        printf("Usage: cd <path>\n");
        return;
    }
    int ret = sys_cd(tokens[1]);
    if (ret < 0){
        printf("cd failed\n");
    }
}

static void handle_mkdir(int token_count, char *tokens[]){
    (void)tokens;
    if (token_count != 2){
        printf("Usage: mkdir <path>\n");
        return;
    }
    int ret = sys_mkdir(tokens[1]);
    if (ret < 0){
        printf("mkdir failed\n");
    }
}


static void handle_rmdir(int token_count, char *tokens[]){
    (void)tokens;
    if (token_count != 2){
        printf("Usage: rmdir <path>\n");
        return;
    }
    int ret = sys_rmdir(tokens[1]);
    if (ret < 0){
        printf("rmdir failed\n");
    }
}

static void handle_ls(int token_count, char *tokens[]){
    int option = 0;
    const char *path = NULL;

    if (token_count > 3){
        printf("Usage: ls [-l] [path]\n");
        return;
    }

    for (int i = 1; i < token_count; i++){
        if (strcmp(tokens[i], "-l") == 0){
            option = 1;
        } else {
            path = tokens[i];
        }
    }

    int ret = sys_ls(path, option);
    if (ret < 0){
        printf("ls failed\n");
    }
}

static void handle_touch(int token_count, char *tokens[]){
    if (token_count != 2){
        printf("Usage: touch <path>\n");
        return;
    }
    int ret = sys_touch(tokens[1]);
    if (ret < 0){
        printf("touch failed\n");
    }
}

static void handle_cat(int token_count, char *tokens[]){
    if (token_count != 2){
        printf("Usage: cat <path>\n");
        return;
    }
    int ret = sys_cat(tokens[1]);
    if (ret < 0){
        printf("cat failed\n");
    }
}

/* Split only echo's arguments at > or >>. Validate the entire command before
 * opening the destination, since O_TRUNC takes effect during open. */
static void handle_echo(int token_count, char *tokens[])
{
    char line[MAX_BUFFER];
    int len = 0;
    const char *path = NULL;
    int flags = 0;

    for (int i = 1; i < token_count; ++i) {
        const char *p = tokens[i];
        if (*p != '>' && len) line[len++] = ' ';
        while (*p && *p != '>') line[len++] = *p++;
        if (!*p) continue;

        ++p;
        flags = O_TRUNC;
        if (*p == '>') {
            flags = O_APPEND;
            ++p;
        }
        if (!*p && i + 1 < token_count) p = tokens[++i];
        path = p;
        while (*p && *p != '>') ++p;
        if (i != token_count - 1 || *p || p == path || p[-1] == '/') {
            printf("Usage: echo [text ...] [> file | >> file]\n");
            return;
        }
    }

    /* Rejoining words cannot exceed the input line, which also held "echo ". */
    line[len++] = '\n';
    line[len] = '\0';
    if (!path) {
        printf("%s", line);
        return;
    }

    int fd = sys_open(path, O_WRONLY | flags);
    if (fd < 0 && sys_touch(path) == 0)
        fd = sys_open(path, O_WRONLY | flags);
    if (fd < 0) {
        printf("echo: cannot open %s\n", path);
        return;
    }
    int written = sys_write(fd, line, len);
    sys_close(fd);
    if (written != len) printf("echo: write failed for %s\n", path);
}

static void handle_ln(int token_count, char *tokens[]){
    if (token_count != 3){
        printf("Usage: ln <src> <dst>\n");
        return;
    }
    int ret = sys_ln(tokens[1], tokens[2]);
    if (ret < 0){
        printf("ln failed\n");
    }
}

static void handle_rm(int token_count, char *tokens[]){
    if (token_count != 2){
        printf("Usage: rm <path>\n");
        return;
    }
    int ret = sys_rm(tokens[1]);
    if (ret < 0){
        printf("rm failed\n");
    }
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
        int overflow = 0;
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
                } else {
                    overflow = 1;
                }
            }
        }
        
        
        // TODO [P3-task1]: parse input
        // note: backspace maybe 8('\b') or 127(delete)

        // TODO [P3-task1]: ps, exec, kill, clear    
        /* Never redirect to a pathname silently cut short by the input limit. */
        if (overflow) printf("Command too long\n");
        else handle_command(buffer);
        /************************************************************/
        /* Do not touch this comment. Reserved for future projects. */
        /************************************************************/   
        len=0;
        buffer[0]='\0';
        printf("> root@UCAS_OS: "); 
    }

    return 0;
}
