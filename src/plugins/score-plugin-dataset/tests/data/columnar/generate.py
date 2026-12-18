#!/usr/bin/env python3
"""Writes the Feather / Arrow IPC and Parquet fixtures of ColumnarReaderTest.cpp.

Needs pyarrow and polars (tested with pyarrow 26.0.1 and polars 2.2.0):
    python3 generate.py [output dir, default: this script's directory]

Every file holds the same rows, described in the test:
row i of 300, in record batches / row groups of 128 rows, has
  time    timestamp[ms, UTC]   2024-01-01T00:00:00Z + 10 ms * i
  x       float64              0.5 * i, null when i % 7 == 3
  n       int32                i - 100
  big     int64                3'000'000'000 + i
  flag    bool                 i % 2 == 0
  label   string               "s<i % 5>", null when i % 11 == 5
  vec     fixed_size_list<float32, 3>  [i, i + 0.5, -i], null when i % 13 == 6
  samples list<float64>        i % 4 times the value i, null when i % 17 == 2
and, in the Arrow files only,
  meta    struct<a: int32, b: string>  {a: i, b: "m<i % 3>"}

constant_lz4.feather and constant_zstd.feather hold 8192 rows, in record
batches of 2048, of
  time    int64                i
  one     float64              1.0
whose constant buffers ZSTD compresses about 560 times (16 KiB in 29 bytes).
"""
import datetime as dt
import os
import sys

import pyarrow as pa
import pyarrow.feather as feather
import pyarrow.ipc as ipc
import pyarrow.parquet as pq
import polars as pl

ROWS = 300
CHUNK = 128


def columns(with_struct):
    base = dt.datetime(2024, 1, 1, tzinfo=dt.timezone.utc)
    cols = {
        "time": pa.array([base + dt.timedelta(milliseconds=10 * i) for i in range(ROWS)],
                         pa.timestamp("ms", tz="UTC")),
        "x": pa.array([None if i % 7 == 3 else 0.5 * i for i in range(ROWS)], pa.float64()),
        "n": pa.array([i - 100 for i in range(ROWS)], pa.int32()),
        "big": pa.array([3_000_000_000 + i for i in range(ROWS)], pa.int64()),
        "flag": pa.array([i % 2 == 0 for i in range(ROWS)], pa.bool_()),
        "label": pa.array([None if i % 11 == 5 else f"s{i % 5}" for i in range(ROWS)],
                          pa.string()),
        "vec": pa.array([None if i % 13 == 6 else [float(i), i + 0.5, float(-i)]
                         for i in range(ROWS)], pa.list_(pa.float32(), 3)),
        "samples": pa.array([None if i % 17 == 2 else [float(i)] * (i % 4)
                             for i in range(ROWS)], pa.list_(pa.float64())),
    }
    if with_struct:
        cols["meta"] = pa.array([{"a": i, "b": f"m{i % 3}"} for i in range(ROWS)],
                                pa.struct([("a", pa.int32()), ("b", pa.string())]))
    return pa.table(cols)


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__))
    os.makedirs(out, exist_ok=True)

    t = columns(True)
    for codec in ("uncompressed", "lz4", "zstd"):
        feather.write_feather(t, os.path.join(out, f"table_{codec}.feather"),
                              compression=codec, chunksize=CHUNK)

    # The stream format, as Arrow writes to a pipe
    with ipc.new_stream(os.path.join(out, "table.arrows"), t.schema) as w:
        for b in t.to_batches(max_chunksize=CHUNK):
            w.write_batch(b)

    # Dictionary-encoded text, as pandas writes a categorical column
    d = pa.table({
        "time": pa.array(list(range(6)), pa.int64()),
        "kind": pa.array(["a", "b", "a", None, "c", "b"]).dictionary_encode(),
    })
    feather.write_feather(d, os.path.join(out, "dictionary.feather"),
                          compression="uncompressed")

    c = pa.table({"time": pa.array(range(8192), pa.int64()),
                  "one": pa.array([1.0] * 8192, pa.float64())})
    for codec in ("lz4", "zstd"):
        feather.write_feather(c, os.path.join(out, f"constant_{codec}.feather"),
                              compression=codec, chunksize=2048)

    p = columns(False)
    for codec in ("none", "snappy", "zstd", "gzip", "lz4"):
        pq.write_table(p, os.path.join(out, f"pyarrow_{codec}.parquet"),
                       compression=codec, row_group_size=CHUNK)

    df = pl.from_arrow(p)
    for codec in ("uncompressed", "snappy", "zstd", "gzip", "lz4"):
        df.write_parquet(os.path.join(out, f"polars_{codec}.parquet"),
                         compression=codec, row_group_size=CHUNK)


if __name__ == "__main__":
    main()
