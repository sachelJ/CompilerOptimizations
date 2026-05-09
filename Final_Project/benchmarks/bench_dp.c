// bench_dp.c
// Integer dynamic programming kernel, modeled after Polybench/nussinov.
// Scores pairs in a sequence using a match bonus and a gap penalty.
//
// kernel_dp(seq, table, n, match, gap) is called from main with:
//   match = 1  -> adds 1 per matched pair (constant arithmetic)
//   gap   = 0  -> gap penalty of 0, so `table[i][j] += gap` is dead (add 0)
//
// Intra-CP cannot fold gap=0 or match=1 inside kernel_dp.
// IPCP sees the single call site and propagates both.

#include <stdio.h>

#define N 3000

static int table[N][N];
static int seq[N];

static int max2(int a, int b) { return a > b ? a : b; }

void kernel_dp(int n, int match, int gap) {
    for (int i = n - 1; i >= 0; i--) {
        for (int j = i + 1; j < n; j++) {
            if (seq[i] == seq[j])
                table[i][j] = max2(table[i][j], table[i+1][j-1] + match);

            table[i][j] = max2(table[i][j], table[i+1][j] + gap);
            table[i][j] = max2(table[i][j], table[i][j-1] + gap);
        }
    }
}

int main() {
    // 4-letter alphabet so some pairs actually match
    for (int i = 0; i < N; i++)
        seq[i] = i % 4;

    for (int i = 0; i < N; i++)
        for (int j = 0; j < N; j++)
            table[i][j] = 0;

    kernel_dp(N, /*match=*/1, /*gap=*/0);

    long long sum = 0;
    for (int j = 1; j < N; j++)
        sum += table[0][j];
    printf("%lld\n", sum & 0xFFFFFF);
    return 0;
}
