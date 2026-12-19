[sgcl](../README.md) › [office](README.md)

# Benchmarks: office

The setup, the machine, the environments and how the timers are read are described with
[the benchmarks of the engine](../../garbage_collector/benchmarks.md). The module's cases are in
`benchmarks/office/office.cpp`, as `office sgcl <op> [n=100000] [seconds=2]`: each writes or reads in memory, one
case a process, and prints the nanoseconds per row. Go's standard library has none of the formats; the references are
Python's, `benchmarks/python/office.py` (openpyxl 3.1.5, fastavro 1.13.1, pyarrow 26.0.0), on the files `office sgcl
dump` writes. Two runs a side, interleaved, on a loaded machine (load average 4 to 22): differences under some 5 %
are noise.

## Spreadsheets

Rows of ten cells (five numbers, three strings, a boolean, an integer), 100 000 of them, written into memory and read
back with every cell visited. ODS has no reference on the machine.

| Case | SGCL, ns a row | Reference, ns a row |
|---|---|---|
| `xlsx_write` | 2 480 to 2 570 | openpyxl 55 650 to 55 680 |
| `xlsx_read` | 12 450 to 12 520 | openpyxl 43 910 to 44 600 |
| `ods_write` | 4 490 to 4 570 | — |
| `ods_read` | 16 740 to 17 810 | — |

Reading is bound by the XML reader (some 0.35 µs a token); writing streams each row into the zip entry as it comes.

## Avro container files

Records of four fields (id, name, score, flag) of a type, written as a container and read back as the type; deflate
blocks, and with no codec (`null`).

| Case | SGCL, ns a record | `fastavro`, ns a record |
|---|---|---|
| `avro_write` | 369 to 380 | 1 796 to 1 823 |
| `avro_null_write` | 209 to 211 | 936 to 981 |
| `avro_read` | 137 to 144 | 873 to 913 |
| `avro_null_read` | 110 to 114 | 873 to 876 |

## Arrow IPC

The same rows as a record batch written as an Arrow file, then the file read and its columns summed.

| Case | SGCL, ns a row | `pyarrow`, ns a row |
|---|---|---|
| `arrow_write` | 58.0 to 59.5 | 122.4 to 122.5 |
| `arrow_read` (the names through `texts()`) | 1.2 | 2.7 to 2.9 |
| `arrow_read_calls` (the names through `text(i)`) | 3.8 to 3.9 | — |
| `arrow_numbers` (the numeric columns alone) | 0.3 | 0.4 to 0.5 |
| `arrow_zstd` (Zstandard bodies) | 26.4 | 10.1 to 10.2 |
| `arrow_rows_as` (the rows as the type) | 82.1 to 82.3 | `to_pylist` 326.5 to 329.4 |

A text read by `text(i)` is a call into the library a value; [texts](arrow_column/texts.md) reads it inline, three
times faster. pyarrow decompresses a batch's buffers on its thread pool: with `use_threads=False` it reads the
Zstandard file in 25.1 ns a row, where this reader, on one thread, takes 26.4.

## See also

- [sgcl::office](README.md)
- [The benchmarks of encoding](../encoding/benchmarks.md): XML Schema against xmllint
