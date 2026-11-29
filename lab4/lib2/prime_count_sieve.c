#include <stdlib.h>

int prime_count(int a, int b) {
    if (b < 2) return 0;
    if (a < 2) a = 2;

    unsigned char *sieve = malloc(b + 1);
    for (int i = 0; i <= b; i++) sieve[i] = 1;
    sieve[0] = sieve[1] = 0;

    for (int p = 2; (long long)p * p <= b; p++) {
        if (!sieve[p]) continue;
        for (int m = p * p; m <= b; m += p) sieve[m] = 0;
    }

    int count = 0;
    for (int i = a; i <= b; i++) if (sieve[i]) count++;
    free(sieve);
    return count;
}
