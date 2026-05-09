// bench_gemm.c
// Integer matrix multiply: C = alpha * A * B + beta * C
// Modeled after Polybench/gemm but with integer types.
//
// Key constants from main: alpha=1, beta=0.
//   beta=0  -> C[i][j] *= 0 -> entire pre-scale loop body becomes dead
//   alpha=1 -> C[i][j] += 1 * ... -> multiply by 1 is removed by instcombine
//
// Intra-CP cannot see these because alpha/beta are formal parameters.
// IPCP propagates them from the single call site in main.

#include <stdio.h>

#define N 300
#define M 300
#define K 300

static int C[N][M];
static int A[N][K];
static int B[K][M];

void kernel_gemm(int ni, int nj, int nk, int alpha, int beta) {
    for (int i = 0; i < ni; i++)
        for (int j = 0; j < nj; j++)
            C[i][j] *= beta;

    for (int i = 0; i < ni; i++)
        for (int k = 0; k < nk; k++)
            for (int j = 0; j < nj; j++)
                C[i][j] += alpha * A[i][k] * B[k][j];
}

int main() {
    for (int i = 0; i < N; i++)
        for (int j = 0; j < K; j++)
            A[i][j] = (i * 7 + j * 3) & 0xFF;

    for (int i = 0; i < K; i++)
        for (int j = 0; j < M; j++)
            B[i][j] = (i * 5 + j * 11) & 0xFF;

    for (int i = 0; i < N; i++)
        for (int j = 0; j < M; j++)
            C[i][j] = (i + j) & 0xFF;

    kernel_gemm(N, M, K, /*alpha=*/1, /*beta=*/0);

    long long sum = 0;
    for (int i = 0; i < N; i++)
        for (int j = 0; j < M; j++)
            sum += C[i][j];
    printf("%lld\n", sum & 0xFFFFFF);
    return 0;
}
