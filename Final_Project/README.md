# CS/ECE 5544 Final Project — Inter-Procedural Constant Propagation

## Setup

Run everything inside the Docker container from `Final_Project/`:

```bash
docker run --rm -it -v "$(pwd):/work" -w /work priyatam19/compiler-opts-lli-stats:llvm21 /bin/bash
```

## Build

```bash
make
```

## Scripts

```bash
bash run_ipcp_tests.sh    # correctness tests (8 cases: simple, nested, recursive)
bash run_benchmark.sh     # instruction count + runtime for benchmark.c
bash run_evaluation.sh    # intra vs inter comparison table across all 4 benchmarks
```

## Run a pass manually

```bash
clang -O0 -Xclang -disable-O0-optnone -emit-llvm -c <file>.c -o <file>.bc
opt -passes=mem2reg <file>.bc -o <file>_m2r.bc
opt -load-pass-plugin=build/unifiedpass.so -passes='interproccp' <file>_m2r.bc -o <file>_ipcp.bc
opt -passes='instcombine,simplifycfg,dce' <file>_ipcp.bc -o <file>_opt.bc
llvm-dis <file>_opt.bc
```

Pass names: `constantprop` (intra, analysis only), `callgraphana`, `interproccp` (inter, transforms IR).

## Benchmarks

Integer programs with functions called from `main` using constant arguments — intra-procedural CP cannot see these, IPCP can.

| File | Modeled after | Key constants | Effect |
|------|--------------|---------------|--------|
| `benchmark.c` | hand-crafted | `mode=1`, `factor=3`, `bias=7` | dead 100-iter loop eliminated |
| `benchmarks/bench_gemm.c` | Polybench `gemm` | `alpha=1`, `beta=0` | scaling loop killed, one multiply removed per inner iteration |
| `benchmarks/bench_stencil.c` | Polybench `jacobi-2d` | `mode=0`, `coeff=1` | dead reflected-boundary branch eliminated, division by 1 removed |
| `benchmarks/bench_dp.c` | Polybench `nussinov` | `match=1`, `gap=0` | add-zero operations eliminated |
