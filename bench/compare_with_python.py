#!/usr/bin/env python3
"""Times the same jobs in fde, pandas, Polars and plain Python.

    python3 bench/compare_with_python.py --fde build/fde --rows 1000000

Every measurement starts a new process and covers the whole job: start-up, reading the CSV file,
computing and producing the answer. Each tool loads only the columns it needs. The file is read once
beforehand, so all tools find it in the operating system's file cache. The answers are compared, so
that a tool cannot win by computing something else.
"""

import argparse
import json
import os
import pathlib
import platform
import statistics
import subprocess
import sys
import tempfile
import time

JOBS = {
    "query": "Filter by tissue, compute log2, average per gene, show the top 10",
    "stats": "Count, mean, standard deviation and quartiles of 4 numeric columns",
    "sort": "Sort all rows by tissue and descending expression, write a CSV file",
}
NUMERIC = ["sample_id", "age", "expression", "p_value"]


# --- The jobs in Python. Each returns a small answer that can be compared. ---------------------------


def pandas_query(path, _):
    import numpy as np
    import pandas as pd

    frame = pd.read_csv(path, usecols=["gene", "tissue", "expression"])
    frame = frame[frame.tissue == "liver"]
    means = np.log2(frame.expression + 1).groupby(frame.gene).mean()
    return means.sort_values(ascending=False).head(10).items()


def pandas_stats(path, _):
    import pandas as pd

    summary = pd.read_csv(path, usecols=NUMERIC).describe()
    return [(name, summary.loc["std", name] + summary.loc["50%", name]) for name in NUMERIC]


def pandas_sort(path, out):
    import pandas as pd

    frame = pd.read_csv(path).sort_values(["tissue", "expression"], ascending=[True, False], kind="stable")
    frame.to_csv(out, index=False)


def polars_query(path, _):
    import polars as pl

    return (
        pl.scan_csv(path)
        .filter(pl.col("tissue") == "liver")
        .group_by("gene")
        .agg((pl.col("expression") + 1).log(2).mean().alias("mean"))
        .sort("mean", descending=True, nulls_last=True)
        .head(10)
        .collect()
        .rows()
    )


def polars_stats(path, _):
    import polars as pl

    summary = pl.scan_csv(path).select(NUMERIC).collect().describe(interpolation="linear")
    rows = {row[0]: row[1:] for row in summary.rows()}
    return [(name, rows["std"][i] + rows["50%"][i]) for i, name in enumerate(NUMERIC)]


def polars_sort(path, out):
    import polars as pl

    pl.read_csv(path).sort(
        ["tissue", "expression"], descending=[False, True], nulls_last=True, maintain_order=True
    ).write_csv(out)


def python_query(path, _):
    import csv
    import math

    totals = {}
    with open(path, newline="") as file:
        for row in csv.DictReader(file):
            if row["tissue"] == "liver" and row["expression"]:
                entry = totals.setdefault(row["gene"], [0, 0.0])
                entry[0] += 1
                entry[1] += math.log2(float(row["expression"]) + 1)
    means = ((gene, total / count) for gene, (count, total) in totals.items())
    return sorted(means, key=lambda item: -item[1])[:10]


def python_stats(path, _):
    import csv

    values = {name: [] for name in NUMERIC}
    with open(path, newline="") as file:
        for row in csv.DictReader(file):
            for name in NUMERIC:
                if row[name]:
                    values[name].append(float(row[name]))
    answer = []
    for name, column in values.items():
        column.sort()
        mean = sum(column) / len(column)
        deviation = (sum((x - mean) ** 2 for x in column) / (len(column) - 1)) ** 0.5
        middle = len(column) // 2
        median = column[middle] if len(column) % 2 else (column[middle - 1] + column[middle]) / 2
        answer.append((name, deviation + median))
    return answer


def python_sort(path, out):
    import csv

    with open(path, newline="") as file:
        reader = csv.reader(file)
        header = next(reader)
        rows = list(reader)
    rows.sort(key=lambda row: (row[2], row[5] == "", -float(row[5] or 0)))
    with open(out, "w", newline="") as file:
        writer = csv.writer(file, lineterminator="\n")
        writer.writerow(header)
        writer.writerows(rows)


# --- Measuring ---------------------------------------------------------------------------------------


def fde_command(fde, job, path, out, threads):
    arguments = {
        "query": ["query", path, "--where", "tissue == 'liver'", "--derive", "level = log2(expression + 1)",
                  "--group-by", "gene", "--agg", "mean(level)", "--sort", "-mean_level", "--limit", "10"],
        "stats": ["stats", path, "--columns", ",".join(NUMERIC), "--format", "csv"],
        "sort": ["query", path, "--sort", "tissue,-expression", "-o", out],
    }[job]
    return [fde, *arguments, "--threads", str(threads)]


def fde_answer(job, text):
    lines = [line.split(",") for line in text.splitlines()]
    if job == "query":
        return [(gene, float(mean)) for gene, mean in lines[1:]]
    std, median = lines[0].index("std"), lines[0].index("median")
    return [(line[0], float(line[std]) + float(line[median])) for line in lines[1:]]


def measure(command):
    """Returns (seconds, peak memory in MB, stdout)."""
    with tempfile.TemporaryFile() as stdout:
        start = time.perf_counter()
        process = subprocess.Popen(command, stdout=stdout)
        _, status, usage = os.wait4(process.pid, 0)
        seconds = time.perf_counter() - start
        process.returncode = os.waitstatus_to_exitcode(status)
        if process.returncode != 0:
            raise SystemExit(f"command failed: {command}")
        stdout.seek(0)
        unit = 1 if platform.system() == "Darwin" else 1024
        return seconds, usage.ru_maxrss * unit / 1e6, stdout.read().decode()


def answers_match(job, first, second, out_first, out_second):
    if job == "sort":
        # Tools print floats slightly differently (1.0 or 1), so compare the order of the rows.
        def ids(path):
            with open(path) as file:
                return [line.split(",", 1)[0] for line in file]

        return ids(out_first) == ids(out_second)
    return len(first) == len(second) and all(
        a[0] == b[0] and abs(a[1] - b[1]) <= 1e-9 * abs(b[1]) for a, b in zip(first, second)
    )


def cpu_name():
    try:
        for line in pathlib.Path("/proc/cpuinfo").read_text().splitlines():
            if line.startswith("model name"):
                return line.split(":", 1)[1].strip()
    except OSError:
        pass
    return platform.processor() or platform.machine()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--fde", default="build/fde", help="path of the fde program")
    parser.add_argument("--rows", type=int, default=1_000_000)
    parser.add_argument("--repeat", type=int, default=3, help="runs per measurement; the median counts")
    parser.add_argument("--skip", action="append", default=[], help="leave out a tool, e.g. python")
    parser.add_argument("--worker", nargs=4, help=argparse.SUPPRESS)
    arguments = parser.parse_args()

    if arguments.worker:
        tool, job, path, out = arguments.worker
        print(json.dumps([[name, value] for name, value in globals()[f"{tool}_{job}"](path, out) or []]))
        return

    cores = os.cpu_count()
    tools = [f"fde, {cores} threads", "fde, 1 thread"]
    versions = [f"Python {platform.python_version()}"]
    for module in ("polars", "pandas"):
        found = subprocess.run([sys.executable, "-c", f"import {module}; print({module}.__version__)"],
                               capture_output=True, text=True)
        if found.returncode == 0:
            tools.append(module)
            versions.append(f"{module} {found.stdout.strip()}")
    tools = [tool for tool in [*tools, "python"] if tool not in arguments.skip]

    with tempfile.TemporaryDirectory() as folder:
        data = os.path.join(folder, "data.csv")
        subprocess.run([arguments.fde, "generate", "--rows", str(arguments.rows), "-o", data], check=True)
        pathlib.Path(data).read_bytes()  # into the file cache

        print(f"Machine: {cpu_name()}, {cores} cores, {platform.system()}; {', '.join(versions)}")
        print(f"Data: {arguments.rows:,} rows, 7 columns, {os.path.getsize(data) / 1e6:.0f} MB; "
              f"median of {arguments.repeat} runs\n")
        for job, description in JOBS.items():
            print(f"**{description}**\n\n| Tool | Time (s) | Compared with fde | Peak memory (MB) |")
            print("|---|---:|---:|---:|")
            reference = None
            for tool in tools:
                out = os.path.join(folder, f"out-{tools.index(tool)}.csv")
                if tool.startswith("fde"):
                    threads = cores if tool == tools[0] else 1
                    command = fde_command(arguments.fde, job, data, out, threads)
                else:
                    command = [sys.executable, __file__, "--worker", tool, job, data, out]
                runs = [measure(command) for _ in range(arguments.repeat)]
                seconds = statistics.median(run[0] for run in runs)
                memory = max(run[1] for run in runs)
                text = runs[0][2]
                answer = None
                if job != "sort":
                    answer = fde_answer(job, text) if tool.startswith("fde") else json.loads(text)
                if reference is None:
                    reference = (seconds, answer, out)
                elif not answers_match(job, answer, reference[1], out, reference[2]):
                    raise SystemExit(f"{tool} computed a different answer for '{job}'")
                print(f"| {tool} | {seconds:.3f} | {seconds / reference[0]:.1f}x | {memory:.0f} |", flush=True)
            print()


if __name__ == "__main__":
    main()
