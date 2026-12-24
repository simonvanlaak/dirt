#include <stdint.h>
#include <stdio.h>

static uint64_t sum_tco(uint64_t rem, uint64_t acc, uint64_t state) {
    while (rem > 0) {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        acc += (state >> 32);
        rem--;
    }
    return acc;
}

int main(void) {
    volatile uint64_t n = 25000000ULL;
    printf("%llu\n", (unsigned long long)sum_tco(n, 0ULL, 1ULL));
    return 0;
}
