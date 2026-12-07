#!/usr/bin/env bash
set -euo pipefail

cd ~/midsemester_project/io_bench

python3 -c "
import pandas as pd

io_df = pd.read_csv('io_results.csv')
io_sum = io_df.groupby(['size_mb', 'method'])['elapsed_ms'].agg(['count', 'mean', 'median', 'std', 'min', 'max']).round(4)
print('=== FILE I/O SUMMARY ===')
print(io_sum.to_string())
"
