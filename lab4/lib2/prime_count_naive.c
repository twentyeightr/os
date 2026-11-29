#include <stddef.h>

int prime_count(int a, int b) {
    if (a < 0) a = 0;
    int count = 0;
    for (int n = a; n <= b; n++) {
        if (n < 2) continue;
        int is_prime = 1;
        for (int d = 2; (long long)d * d <= n; d++) {
            if (n % d == 0) {
                is_prime = 0;
                break;
            }
        }
        if (is_prime) count++;
    }
    return count;
}
