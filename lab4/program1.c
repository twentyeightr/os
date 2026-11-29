#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int  prime_count(int a, int b);
char* convert(int x);

int main(void) {
    char line[256];
    while (1) {
        printf("> ");
        fflush(stdout);
        if (!fgets(line, sizeof(line), stdin)) break;

        char* tok = strtok(line, " \n");
        if (!tok) continue;
        int cmd = atoi(tok);

        if (cmd == 1) {
            char* a = strtok(NULL, " \n");
            char* b = strtok(NULL, " \n");
            if (!a || !b) {
                printf("usage: 1 <a> <b>\n");
                continue;
            }
            int res = prime_count(atoi(a), atoi(b));
            printf("prime_count(%d, %d) = %d\n", atoi(a), atoi(b), res);
        }
        else if (cmd == 2) {
            char* x = strtok(NULL, " \n");
            if (!x) { printf("usage: 2 <x>\n"); continue; }
            char* res = convert(atoi(x));
            printf("convert(%d) = %s\n", atoi(x), res);
            free(res);
        }
        else if (cmd == 0) {
            printf("program1.c uses only the linked implementation (cmd 0 ignored)\n");
        }
        else {
            printf("unknown command.\n");
        }
    }
    return 0;
}
