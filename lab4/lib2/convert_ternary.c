#include <stdlib.h>
#include <string.h>

char *convert(int x) {
    if (x == 0) {
        char *r = malloc(2);
        strcpy(r, "0");
        return r;
    }
    int neg = x < 0;
    unsigned int u = neg ? -(unsigned int)x : (unsigned int)x;

    char buf[64];
    int i = 0;
    while (u > 0) {
        buf[i++] = '0' + (u % 3);
        u /= 3;
    }
    if (neg) buf[i++] = '-';

    char *res = malloc(i + 1);
    for (int j = 0; j < i; j++) res[j] = buf[i - 1 - j];
    res[i] = '\0';
    return res;
}
