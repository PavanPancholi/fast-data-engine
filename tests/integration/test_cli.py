"""Runs the fde program on random data and compares every answer with pandas.

pandas is an independent implementation, so a bug would have to exist in both to go unnoticed.
"""

import io
import json
import os
import pathlib
import subprocess

import numpy as np
import pandas as pd
import pytest

FDE = os.environ.get(
    "FDE_BINARY", str(pathlib.Path(__file__).resolve().parents[2] / "build" / "fde")
)


def run(*arguments, stdin=None, check=True):
    result = subprocess.run(
        [FDE, *map(str, arguments)], input=stdin, capture_output=True, text=True, timeout=300
    )
    if check:
        assert result.returncode == 0, result.stderr
    return result


def read(text, **options):
    # By default pandas trades the last digit of a number for speed. We compare exact values.
    return pd.read_csv(io.StringIO(text), float_precision="round_trip", **options)


def query(*arguments):
    return read(run("query", *arguments).stdout)


def assert_same(actual, expected, **options):
    pd.testing.assert_frame_equal(
        actual.reset_index(drop=True), expected.reset_index(drop=True), check_dtype=False, **options
    )


@pytest.fixture(scope="module")
def data(tmp_path_factory):
    """150,000 rows, enough to be split between threads, with missing values in most columns."""
    random = np.random.default_rng(0)
    rows = 150_000
    frame = pd.DataFrame(
        {
            "id": np.arange(rows),
            "gene": random.choice([f"G{i}" for i in range(300)], rows),
            "tissue": random.choice(["liver", "lung", "brain, cortex", 'the "gut"', None], rows),
            "age": random.integers(-50, 90, rows),
            "level": np.where(random.random(rows) < 0.05, np.nan, random.lognormal(1, 2, rows)),
        }
    )
    path = tmp_path_factory.mktemp("data") / "data.csv"
    frame.to_csv(path, index=False)
    return path, frame


def test_unchanged_round_trip(data):
    path, frame = data
    assert_same(query(path), frame, check_exact=True)


@pytest.mark.parametrize(
    "condition, expected",
    [
        ("level > 5 and age <= 40", lambda f: (f.level > 5) & (f.age <= 40)),
        ("tissue == 'brain, cortex'", lambda f: f.tissue == "brain, cortex"),
        ("tissue != 'liver'", lambda f: f.tissue.notna() & (f.tissue != "liver")),
        ("not (level > 5)", lambda f: f.level <= 5),
        ("gene in ('G1', 'G2') or level is null", lambda f: f.gene.isin(["G1", "G2"]) | f.level.isna()),
        ("log2(level + 1) * 2 > age / 10", lambda f: np.log2(f.level + 1) * 2 > f.age / 10),
        ("gene contains '29'", lambda f: f.gene.str.contains("29")),
    ],
)
def test_where(data, condition, expected):
    path, frame = data
    assert_same(query(path, "--where", condition), frame[expected(frame)], check_exact=True)


def test_derive_and_select(data):
    path, frame = data
    actual = query(path, "--derive", "score = sqrt(level) - age", "--where", "score > 0",
                   "--select", "score,id")
    score = np.sqrt(frame.level) - frame.age
    expected = pd.DataFrame({"score": score, "id": frame.id})[score > 0]
    assert_same(actual, expected, rtol=1e-14)


@pytest.mark.parametrize("algorithm", ["auto", "std", "merge", "radix"])
def test_sort(data, algorithm):
    path, frame = data
    actual = query(path, "--sort", "tissue,-level", "--sort-algorithm", algorithm)
    expected = frame.sort_values(["tissue", "level"], ascending=[True, False], kind="stable",
                                 na_position="last")
    assert_same(actual, expected, check_exact=True)


def test_sort_with_limit(data):
    path, frame = data
    actual = query(path, "--sort", "-age,id", "--limit", 25, "--select", "id")
    expected = frame.sort_values(["age", "id"], ascending=[False, True]).head(25)[["id"]]
    assert_same(actual, expected)


def test_group_by(data):
    path, frame = data
    actual = query(path, "--group-by", "gene,tissue",
                   "--agg", "count(), count(level), sum(level), mean(level), min(level), max(level), std(level)",
                   "--sort", "gene,tissue")
    grouped = frame.groupby(["gene", "tissue"], dropna=False)["level"]
    expected = grouped.agg(["size", "count", "sum", "mean", "min", "max", "std"]).reset_index()
    expected.columns = ["gene", "tissue", "count", "count_level", "sum_level", "mean_level",
                        "min_level", "max_level", "std_level"]
    expected = expected.sort_values(["gene", "tissue"], na_position="last")
    assert_same(actual, expected, rtol=1e-10)


def test_stats(data):
    path, frame = data
    actual = read(run("stats", path, "--format", "csv").stdout).set_index("column")
    expected = frame[["id", "age", "level"]].describe()
    for column in expected:
        for ours, theirs in [("count", "count"), ("mean", "mean"), ("std", "std"), ("min", "min"),
                             ("p25", "25%"), ("median", "50%"), ("p75", "75%"), ("max", "max")]:
            assert actual.loc[column, ours] == pytest.approx(expected.loc[theirs, column], rel=1e-12)
    assert actual.loc["tissue", "distinct"] == frame.tissue.nunique()
    assert actual.loc["tissue", "missing"] == frame.tissue.isna().sum()


def test_corr(data):
    path, frame = data
    actual = read(run("corr", path, "--format", "csv").stdout, index_col="column")
    expected = frame[["id", "age", "level"]].corr()
    np.testing.assert_allclose(actual.to_numpy(), expected.to_numpy(), rtol=1e-9, atol=1e-12)


@pytest.mark.parametrize("method", ["hash", "sorted", "scan"])
def test_lookup(data, method, tmp_path):
    path, frame = data
    wanted = tmp_path / "genes.txt"
    wanted.write_text("G7\nG8\nnot-a-gene\n")
    result = run("lookup", path, "--column", "gene", "--values", "G7,G9", "--values-file", wanted,
                 "--method", method)
    expected = frame[frame.gene.isin(["G7", "G8", "G9"])]
    assert_same(read(result.stdout), expected, check_exact=True)


def test_same_output_for_any_thread_count(data):
    path, _ = data
    arguments = ["query", path, "--group-by", "gene", "--agg", "sum(level), std(level)"]
    outputs = {run(*arguments, "--threads", threads).stdout for threads in (1, 2, 3, 8)}
    assert len(outputs) == 1


def test_json_lines(data):
    path, frame = data
    lines = run("query", path, "--limit", 200, "--format", "jsonl").stdout.splitlines()
    for line, (_, row) in zip(lines, frame.head(200).iterrows(), strict=True):
        record = json.loads(line)
        assert record["id"] == row.id
        assert record["tissue"] == (None if pd.isna(row.tissue) else row.tissue)


def test_stdin_tabs_and_output_file(tmp_path):
    out = tmp_path / "out.tsv"
    run("query", "-", "--delimiter", "tab", "--sort", "-x", "-o", out, stdin="x\ty\n1\ta b\n2\tc,d\n")
    assert out.read_text() == "x\ty\n2\tc,d\n1\ta b\n"


def test_output_can_replace_the_input(tmp_path):
    path = tmp_path / "data.csv"
    path.write_text("x\n3\n1\n2\n")
    run("query", path, "--sort", "x", "-o", path)
    assert path.read_text() == "x\n1\n2\n3\n"


def test_report(data, tmp_path):
    path, frame = data
    report = tmp_path / "report.json"
    run("query", path, "--where", "age > 0", "-o", tmp_path / "out.csv", "--report", report)
    content = json.loads(report.read_text())
    assert [stage["name"] for stage in content["stages"]] == ["read", "filter", "write"]
    assert content["stages"][0]["rows"] == len(frame)
    assert content["stages"][1]["rows"] == (frame.age > 0).sum()
    assert content["peak_memory_bytes"] > 0


@pytest.mark.parametrize(
    "arguments, message",
    [
        (["query", "missing.csv"], "cannot open 'missing.csv'"),
        (["query", "-", "--where", "y > 1"], "unknown column 'y'"),
        (["query", "-", "--where", "x >"], "expected a value"),
        (["query", "-", "--agg", "sum(x)"], "--agg needs --group-by"),
        (["query", "-", "--sort-algorithm", "bogo"], "unknown sort algorithm"),
        (["query", "-", "--threads", "many"], "needs a whole number"),
        (["query"], "needs an input file"),
        (["fly"], "unknown command"),
        (["stats", "-", "--nope"], "unknown option"),
    ],
)
def test_mistakes_give_a_clear_message(arguments, message):
    result = run(*arguments, stdin="x\n1\n", check=False)
    assert result.returncode == 1
    assert message in result.stderr
    assert result.stdout == ""


def test_bad_row_names_the_line_or_is_skipped():
    text = "a,b\n1,2\n3\n4,5\n"
    failed = run("query", "-", stdin=text, check=False)
    assert failed.returncode == 1 and "line 3: expected 2 fields but found 1" in failed.stderr
    skipped = run("query", "-", "--skip-bad-rows", stdin=text)
    assert skipped.stdout == "a,b\n1,2\n4,5\n"
    assert "skipped 1 rows" in skipped.stderr
