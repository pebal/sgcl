# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# The references of bench_office (benchmarks/office/office.cpp): openpyxl,
# fastavro and pyarrow (the scratch venv ~/Programming/oracles/venv-g14) on
# the same shapes of data; the read cases on the files bench_office dumps:
#   bench_office sgcl dump <dir> 100000
#   ~/Programming/oracles/venv-g14/bin/python3 -I benchmarks/python/office.py <op> <dir> [n=100000] [seconds=2]
# ops: xlsx_write xlsx_read xlsx_read_all avro_write avro_read avro_null_write avro_null_read avro_resolved_read
# arrow_write arrow_read arrow_numbers arrow_zstd arrow_rows_as arrow_to_json arrow_to_json_text. Prints nanoseconds
# per operation and per row in bench_office's form.
import io
import sys
import time

op = sys.argv[1]
d = sys.argv[2]
n = int(sys.argv[3]) if len(sys.argv) > 3 else 100000
seconds = float(sys.argv[4]) if len(sys.argv) > 4 else 2.0

SCHEMA = {"type": "record", "name": "rec", "fields": [{"name": "id", "type": "long"}, {"name": "name", "type": "string"},
                                                      {"name": "score", "type": "double"}, {"name": "flag", "type": "boolean"}]}


def records():
    return [{"id": i * 7919, "name": "name-%d" % i, "score": i * 0.5, "flag": i % 2 == 0} for i in range(n)]


def run(f):
    f()
    count = 0
    t0 = time.perf_counter()
    while time.perf_counter() - t0 < seconds:
        f()
        count += 1
    if count == 0:
        count = 1
    return (time.perf_counter() - t0) / count * 1e9


if op == 'xlsx_write':
    import openpyxl

    def f():
        wb = openpyxl.Workbook(write_only=True)
        ws = wb.create_sheet('S')
        for r in range(n):
            ws.append([float(r), r * 1.5, r / 3, r + 0.25, r * 2.0, 'text %d' % r, 'x', 'label', r % 2 == 0, r])
        out = io.BytesIO()
        wb.save(out)
        return out
elif op == 'xlsx_read':
    import openpyxl
    data = open(d + '/book.xlsx', 'rb').read()

    def f():
        wb = openpyxl.load_workbook(io.BytesIO(data), read_only=True)
        cells = 0
        s = 0.0
        for row in wb['S'].iter_rows(values_only=True):
            for v in row:
                cells += 1
                if isinstance(v, (int, float)) and not isinstance(v, bool):
                    s += v
        wb.close()
        return cells
elif op == 'xlsx_read_all':
    import openpyxl
    data = open(d + '/book.xlsx', 'rb').read()

    def f():
        wb = openpyxl.load_workbook(io.BytesIO(data), read_only=True)
        rows = list(wb['S'].iter_rows(values_only=True))
        wb.close()
        cells = 0
        s = 0.0
        for row in rows:
            for v in row:
                cells += 1
                if isinstance(v, (int, float)) and not isinstance(v, bool):
                    s += v
        return cells
elif op in ('avro_write', 'avro_null_write'):
    import fastavro
    parsed = fastavro.parse_schema(SCHEMA)
    rs = records()
    codec = 'deflate' if op == 'avro_write' else 'null'

    def f():
        out = io.BytesIO()
        fastavro.writer(out, parsed, rs, codec=codec)
        return out
elif op in ('avro_read', 'avro_null_read'):
    import fastavro
    data = open(d + ('/data.avro' if op == 'avro_read' else '/data_null.avro'), 'rb').read()

    def f():
        s = 0.0
        for r in fastavro.reader(io.BytesIO(data)):
            s += r['score'] + r['id'] + len(r['name'])
        return s
elif op == 'avro_resolved_read':
    import fastavro
    data = open(d + '/data.avro', 'rb').read()
    reader = fastavro.parse_schema({"type": "record", "name": "rec", "fields": [
        {"name": "flag", "type": "boolean"}, {"name": "score", "type": "double"}, {"name": "name", "type": "string"},
        {"name": "id", "type": "long"}, {"name": "extra", "type": "string", "default": "x"}]})

    def f():
        s = 0.0
        for r in fastavro.reader(io.BytesIO(data), reader_schema=reader):
            s += r['score'] + r['id'] + len(r['name'])
        return s
elif op == 'arrow_write':
    import pyarrow as pa
    rs = records()

    def f():
        t = pa.Table.from_pylist(rs)
        sink = pa.BufferOutputStream()
        with pa.ipc.new_file(sink, t.schema) as w:
            w.write_table(t)
        return sink.getvalue()
elif op in ('arrow_read', 'arrow_numbers', 'arrow_zstd'):
    import pyarrow as pa
    import pyarrow.compute as pc
    data = open(d + ('/data_zstd.arrow' if op == 'arrow_zstd' else '/data.arrow'), 'rb').read()
    texts = op != 'arrow_numbers'

    def f():
        t = pa.ipc.open_file(pa.BufferReader(data)).read_all()
        s = pc.sum(t['id']).as_py() + pc.sum(t['score']).as_py()
        if texts:
            s += pc.sum(pc.utf8_length(t['name'])).as_py()
        return s
elif op == 'arrow_rows_as':
    import pyarrow as pa
    data = open(d + '/data.arrow', 'rb').read()

    def f():
        s = 0.0
        for r in pa.ipc.open_file(pa.BufferReader(data)).read_all().to_pylist():
            s += r['score'] + r['id'] + len(r['name'])
        return s
elif op == 'arrow_to_json' or op == 'arrow_to_json_text':
    import json
    import pyarrow as pa
    data = open(d + ('/nested.arrow' if op == 'arrow_to_json' else '/text.arrow'), 'rb').read()

    def f():
        parts = 0
        r =pa.ipc.open_file(pa.BufferReader(data))
        for i in range(r.num_record_batches):
            for row in r.get_batch(i).column(1).to_pylist():
                parts += len(json.dumps(row))
        return parts
else:
    sys.exit('unknown op ' + op)

ns = run(f)
print('office python %s n=%d: %.0f ns/op, %.1f ns/row' % (op, n, ns, ns / n))
