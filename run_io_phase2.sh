#!/usr/bin/env bash
set -euo pipefail

cd ~/midsemester_project/io_bench
gcc -O2 -Wall io_bench.c -o io_bench

echo "method,size_mb,trial,elapsed_ms" > io_results.csv
for size in 1 16 64; do
  for method in readwrite stdio mmap sendfile; do
    ./io_bench "$method" "$size" 15 >> io_results.csv
  done
done

wc -l io_results.csv
head -n 10 io_results.csv
