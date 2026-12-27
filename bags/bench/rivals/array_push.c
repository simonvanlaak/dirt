#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

int main(void) {
    const uint64_t n = 2000000ULL;
    uint64_t cap = 4;
    uint64_t len = 0;
    uint64_t *arr = (uint64_t *)calloc(cap, sizeof(uint64_t));
    if (!arr) return 1;
    for (uint64_t i = 0; i < n; i++) {
        if (len >= cap) {
            cap *= 2;
            arr = (uint64_t *)realloc(arr, cap * sizeof(uint64_t));
            if (!arr) return 1;
        }
        arr[len++] = i * 3ULL + 1ULL;
    }
    for (uint64_t i = 0; i < n; i++) {
        arr[i] = arr[i] ^ (i * 7ULL);
    }
    uint64_t total = 0;
    for (uint64_t i = 0; i < n; i++) {
        total += arr[i];
    }
    free(arr);
    printf("%llu\n", (unsigned long long)total);
    return 0;
}
