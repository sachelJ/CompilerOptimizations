// bench_stencil.c
// 1-D Jacobi stencil, modeled after Polybench/jacobi-2d but integer and 1-D.
//
// kernel_stencil(data, tmp, n, coeff, mode) is called from main with:
//   coeff = 1  -> division `/ coeff` becomes `/ 1` -> eliminated by instcombine
//   mode  = 0  -> selects the standard path; mode==1 path (reflected boundary) is dead
//
// Intra-CP sees coeff and mode as unknown formal parameters.
// IPCP propagates coeff=1 and mode=0 from main's single call site.

#include <stdio.h>

#define N 4000
#define TSTEPS 2000

static int data[N];
static int tmp[N];

void kernel_stencil(int n, int tsteps, int coeff, int mode) {
    for (int t = 0; t < tsteps; t++) {
        if (mode == 0) {
            // standard interior sweep
            for (int i = 1; i < n - 1; i++)
                tmp[i] = (data[i - 1] + data[i] + data[i + 1]) / coeff;
        } else {
            // reflected boundary (dead when mode=0 is propagated)
            for (int i = 1; i < n - 1; i++)
                tmp[i] = (data[n - i - 2] + data[n - i - 1] + data[n - i]) / coeff;
        }
        for (int i = 1; i < n - 1; i++)
            data[i] = tmp[i];
    }
}

int main() {
    for (int i = 0; i < N; i++)
        data[i] = i & 0xFF;

    kernel_stencil(N, TSTEPS, /*coeff=*/1, /*mode=*/0);

    long long sum = 0;
    for (int i = 0; i < N; i++)
        sum += data[i];
    printf("%lld\n", sum & 0xFFFFFF);
    return 0;
}
