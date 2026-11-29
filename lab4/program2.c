#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>

typedef int  (*prime_count_fn)(int, int);
typedef char* (*convert_fn)(int);

#define LIB1 "./libimpl1.so"
#define LIB2 "./libimpl2.so"

int main(void) {
    const char* paths[2] = { LIB1, LIB2 };
    void* handles[2] = { 0, 0 };
    prime_count_fn pc = NULL;
    convert_fn cv = NULL;
    int current = -1;

    void load(int idx) {
        if (current == idx) {
            printf("already using %s\n", paths[idx]);
            return;
        }
        if (handles[idx]) {
            current = idx;
        }
        else {
            void* h = dlopen(paths[idx], RTLD_LAZY);
            if (!h) {
                fprintf(stderr, "dlopen(%s): %s\n", paths[idx], dlerror());
                return;
            }
            prime_count_fn f1 = (prime_count_fn)dlsym(h, "prime_count");
            convert_fn f2 = (convert_fn)dlsym(h, "convert");
            const char* err;
            if ((err = dlerror()) != NULL) {
                fprintf(stderr, "dlsym: %s\n", err);
                dlclose(h);
                return;
            }
            handles[idx] = h;
            if (current == -1) {
                (void)f1;
                (void)f2;
            }
            current = idx;
        }
        pc = (prime_count_fn)dlsym(handles[idx], "prime_count");
        cv = (convert_fn)dlsym(handles[idx], "convert");
        printf("switched to %s\n", paths[idx]);
    }

    load(0);

    char line[256];
    while (1) {
        printf("> ");
        fflush(stdout);
        if (!fgets(line, sizeof(line), stdin)) break;

        char* tok = strtok(line, " \n");
        if (!tok) continue;
        int cmd = atoi(tok);

        if (cmd == 0) {
            load(current == 0 ? 1 : 0);
        }
        else if (cmd == 1) {
            char* a = strtok(NULL, " \n");
            char* b = strtok(NULL, " \n");
            if (!a || !b) {
                printf("usage: 1 <a> <b>\n");
                continue;
            }
            printf("prime_count(%d, %d) = %d\n", atoi(a), atoi(b), pc(atoi(a), atoi(b)));
        }
        else if (cmd == 2) {
            char* x = strtok(NULL, " \n");
            if (!x) {
                printf("usage: 2 <x>\n");
                continue;
            }
            char* res = cv(atoi(x));
            printf("convert(%d) = %s\n", atoi(x), res);
            free(res);
        }
        else {
            printf("unknown command.\n");
        }
    }

    for (int i = 0; i < 2; i++) if (handles[i]) dlclose(handles[i]);
    return 0;
}
