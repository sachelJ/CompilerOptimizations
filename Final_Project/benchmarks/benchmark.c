#include <stdio.h>

// Two execution paths. When mode=1 (always from main), the mode==0 branch
// is dead code - IPCP + simplifycfg will eliminate the inner loop entirely.
int compute(int x, int mode) {
    if (mode == 0) {
        // dead path: 100-iteration multiply loop
        int result = 0;
        for (int i = 0; i < 100; i++)
            result += x * i;
        return result;
    } else {
        // live path: single multiply
        return x * 4950;
    }
}

// Factor and bias are always the same constants from main.
// After IPCP, x * factor + bias becomes x * 3 + 7.
int scale_bias(int x, int factor, int bias) {
    return x * factor + bias;
}

int main() {
    long long result = 0;
    for (int i = 0; i < 2000000; i++) {
        result += compute(i & 0xFF, 1);        // mode is always 1
        result += scale_bias(i & 0xFF, 3, 7);  // factor=3, bias=7 always
    }
    printf("%lld\n", result & 0xFFFFFF);
    return 0;
}
