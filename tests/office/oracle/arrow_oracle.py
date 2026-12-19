# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# The Arrow oracle of tests/office (pyarrow, run as a program from the
# scratch venv ~/Programming/oracles/venv-g14, python3 -I):
#
#   arrow_oracle.py write <out> <file|stream> <none|lz4|zstd> [batches]
#        a table of every type pyarrow writes, in batches, dictionaries included
#   arrow_oracle.py dump <in>
#        the file or stream read: a line a cell, "batch row column\tjson" (the
#        canonical JSON of tests/office/arrow.cpp: numbers, texts, booleans,
#        null; binary in base64; decimals as their text; temporal values as
#        their integer units; intervals as arrays; lists arrays; structs and
#        maps objects; unions, dictionaries and runs their values)
#   arrow_oracle.py schema <in>
#        each field's name and pyarrow's type, a line each
#   arrow_oracle.py deltas <out> <file|stream> <n>
#        one dictionary-encoded string column, n batches of a row: each
#        batch's dictionary one string longer, written as a delta
#   arrow_oracle.py dictcols <out> <d>
#        a stream of one row of d dictionary-encoded columns (a dictionary each)
#   arrow_oracle.py relist <in> <out> <block> <times>
#        an Arrow file whose footer lists dictionary block <block> <times>
#        more times (a new vector of blocks after the footer's own, the
#        footer's field pointed at it)
#   arrow_oracle.py badoffsets <out>
#        a stream of a batch of an int64 column and a utf8 column whose
#        offsets decrease (0 5 2 6: the buffers' sizes right), unvalidated
#   arrow_oracle.py nullviews <out>
#        a stream of a batch of one large_list_view<int32> column of 4 rows:
#        [1, 2], two nulls whose offsets and sizes would overflow an int64
#        when added (1 + INT64_MAX, INT64_MAX + INT64_MAX), [3]
#   arrow_oracle.py deltaovf <out>
#        a stream of a large_utf8 dictionary ["xx", "yyy"] (a batch of
#        indices 0 1) and its delta ["a", "bb", "ccc"] (a batch of 0 to 4),
#        the delta's offsets 0 1 3 6 as pyarrow wrote them with the 3
#        replaced by INT64_MAX - 2 (its first and last kept)
#   arrow_oracle.py relistbatch <in> <out> <block> <times>
#        as relist, for the footer's record batch blocks
#   arrow_oracle.py crosslist <in> <out>
#        an Arrow file whose footer lists its first dictionary block among
#        its record batch blocks too
#   arrow_oracle.py zeros <out> <n> <zstd|lz4>
#        a file of one batch of an int64 column of n zeros, compressed
#   arrow_oracle.py wide <out> <columns> <rows>
#        a stream of one batch of int8 columns c0, c1, ... of zeros
#   arrow_oracle.py nulldeltas <out> <string|bool>
#        a stream of one dictionary-encoded column whose dictionary holds
#        nulls, a batch after each delta (a value, or a null, a delta)
#   arrow_oracle.py nullflood <out> <values> <deltas>
#        a stream of one dictionary-encoded int8 column: a dictionary of
#        <values> values, the first a null, then <deltas> deltas of a null
#        each, a batch after each
#   arrow_oracle.py nulls <out> <columns> <rows> <zstd|lz4>
#        a file of one batch of <columns> int64 columns of <rows> nulls each, compressed
#   arrow_oracle.py bigscale <out>
#        a stream of one batch of decimal columns of scales past plain text
#        (2^31 - 1, 100 000, 77, -65, -2^31) and next to them (76, -64),
#        values 12345, -12345 and 0; prints each value as Python's
#        str(Decimal) and format(d, "f") write it, "column row\tscientific\tplain"
#        (plain "-" past 1000 places; pyarrow keeps the
#        bytes; its own reading of such scales fails on the context)
#   arrow_oracle.py zerowidth <out> <file|stream> <none|lz4|zstd>
#        a table of zero-width values in two batches: binary(0), a
#        fixed-size list of 0 int32s, a fixed-size list of 2 binary(0)s, a
#        fixed-size list of 0 binary(0)s, a dictionary of binary(0); nulls
#        among them
#   arrow_oracle.py zerodeltas <out>
#        a stream of one dictionary-encoded binary(0) column (a null in its
#        dictionary), a batch after each delta of one value
#   arrow_oracle.py rlebomb <out> <columns> <rows> <scale>
#        a zstd file of one batch of <columns> int64 columns of <rows> random
#        values, each column's frame replaced by a Zstandard frame of the
#        same length made of RLE blocks of 128 KiB zeros (4 bytes each, the
#        most a frame makes of its bytes) and a last raw block; each buffer's
#        uncompressed length what its frame makes times <scale>
#   arrow_oracle.py unions <out> <k> <rows> [odd]
#        a stream of one sparse union column of min(k, 127) null branches,
#        row i of branch i % k (the type ids written: 0, 1, ...; with odd,
#        min(k, 63) branches of the ids 1, 3, 5, ...)
#   arrow_oracle.py smallunions <out> <n> <ids> [struct]
#        a stream of n sparse union columns of 2 null branches and 4 rows,
#        the ids 0 1 (ids "id") or 3 1 (ids "odd"), rows of each in turn;
#        with struct, one struct column of n such unions and 1 row (package
#        1313, fix round 1: a union's fixed work, the benchmark's small case)
#   arrow_oracle.py structwide <out> <n>
#        a stream of one row of one struct column of n int8 children
#   arrow_oracle.py views <out> <n>
#        a stream of one utf8_view column of n rows of 40 bytes, each row's
#        bytes a data buffer of its own; prints the data buffers' count
#   arrow_oracle.py unioncols <out> <n> [branches]
#        a stream of one batch of n sparse union columns of 2 null branches
#        (or `branches`, the ids 0, 1, ...) and 4 rows each, rows of the
#        first two branches in turn
#   arrow_oracle.py structcols <out> <n>
#        a stream of one row of n struct columns of one int8 child each
#   arrow_oracle.py batches <out> <n> <none|zstd>
#        a file of n batches of one row of one int64 column (a null),
#        compressed or not: n batches of one buffer each
#   arrow_oracle.py viewcols <out> <n>
#        a stream of one row of n utf8_view columns, each row 40 bytes, a
#        data buffer a column
#   arrow_oracle.py unionids <out> <case> [times] [pad]
#        a stream of one batch of one union column of 4 rows (each of the
#        rows below and of the children's values given `times` times, 1 by
#        default: 4 x times rows), its type ids (the schema's) and its rows'
#        ids as the case says (package 1313); with pad, `pad` null branches
#        after the case's, of the ids 100, 101, ... (2, 3, ... for noids),
#        which no row names and extra's cut of one child takes the last of
#        (its third id then a branch's: 5 again, the int8 branch's):
#        codes      sparse, ids 5 7, rows 5 7 7 5 (branches int64, utf8)
#        dense      dense, ids 5 7, rows 5 7 7 5, offsets 0 0 1 1
#        noids      sparse, ids 0 1 written and the schema's ids taken
#                   out (Union.typeIds absent: 0, 1, ...), rows 0 1 1 0
#        dup        sparse, ids 5 7 written, rows 5 5 5 5, the ids made 5 5
#        extra      sparse of three branches, ids 5 7 9 written, rows
#                   5 7 7 5, the ids made 5 7 5 and the children two:
#                   more ids than children, the third naming 5 again
#        negative   sparse, ids 5 7 written, rows 5 7 7 5, the id 5 made -3
#                   in the schema and in the rows
#        wide       sparse, ids 5 7 written, rows 5 7 7 5, the id 7 made 263
#                   (an int32 past int8 whose low byte is 7)
#        noid       sparse, ids 5 7, rows 5 7 7 5 made 5 7 6 5 (an id of no
#                   branch)
#   arrow_oracle.py check <in>
#        a stream's batches read and validated in full: "valid", or
#        "refused: " and pyarrow's reason (its dump of such a stream may
#        crash: an id of no branch is read without a check)
import base64
import datetime
import decimal
import json
import struct
import sys

import pyarrow as pa
import pyarrow.ipc as ipc


def table():
    n = 7
    def nulls(values):
        return [v if i % 3 != 1 else None for i, v in enumerate(values)]
    ints = [0, 1, -1, 127, -128, 42, 7]
    cols = {
        "b": pa.array(nulls([True, False, True, True, False, True, False]), pa.bool_()),
        "i8": pa.array(nulls(ints), pa.int8()),
        "i16": pa.array(nulls([x * 200 for x in ints]), pa.int16()),
        "i32": pa.array(nulls([x * 70000 for x in ints]), pa.int32()),
        "i64": pa.array(nulls([x * 10**15 for x in ints]), pa.int64()),
        "u8": pa.array([0, 1, 255, 3, 4, 5, 6], pa.uint8()),
        "u16": pa.array([0, 65535, 2, 3, 4, 5, 6], pa.uint16()),
        "u32": pa.array([0, 4294967295, 2, 3, 4, 5, 6], pa.uint32()),
        "u64": pa.array([0, 2**63 + 5, 2, 3, 4, 5, 6], pa.uint64()),
        "f16": pa.array([0.5, -2.0, 65504.0, None, 1.0, 0.25, 3.0], pa.float16()),
        "f32": pa.array(nulls([0.5, -2.5, 1e30, 3.25, 0.0, -0.125, 1.5]), pa.float32()),
        "f64": pa.array(nulls([0.1, -2.5, 1e300, 3.25, 0.0, -0.125, 1.5]), pa.float64()),
        "d128": pa.array(nulls([decimal.Decimal("1.23"), decimal.Decimal("-0.01"), decimal.Decimal("99999999.99"), decimal.Decimal("0"), decimal.Decimal("5.5"), decimal.Decimal("-7.25"), decimal.Decimal("1")]), pa.decimal128(10, 2)),
        "d256": pa.array([decimal.Decimal("1.5")] * n, pa.decimal256(40, 1)),
        "s": pa.array(nulls(["", "a", "zażółć", "😀", "long text " * 3, "x", "y"]), pa.string()),
        "ls": pa.array(nulls(["a", "", "b", "c", "d", "e", "f"]), pa.large_string()),
        "bin": pa.array(nulls([b"", b"\x00\xff", b"abc", b"d", b"e", b"f", b"g"]), pa.binary()),
        "lbin": pa.array([b"x"] * n, pa.large_binary()),
        "fsb": pa.array([b"abcd", b"efgh", None, b"ijkl", b"mnop", b"qrst", b"uvwx"], pa.binary(4)),
        "sv": pa.array(["short", "a string longer than twelve", None, "", "x" * 20, "y", "z"], pa.string_view()),
        "bv": pa.array([b"short", b"a binary longer than twelve", None, b"", b"x" * 20, b"y", b"z"], pa.binary_view()),
        "d32": pa.array(nulls([datetime.date(2024, 2, 29), datetime.date(1970, 1, 1), datetime.date(1900, 3, 1)] + [datetime.date(2000, 1, 1)] * 4), pa.date32()),
        "d64": pa.array([datetime.date(2024, 2, 29)] * n, pa.date64()),
        "t32": pa.array([datetime.time(1, 2, 3)] * n, pa.time32("ms")),
        "t64": pa.array([datetime.time(23, 59, 59, 999999)] * n, pa.time64("us")),
        "ts": pa.array(nulls([datetime.datetime(2024, 2, 29, 13, 45, 30, 123456)] * n), pa.timestamp("us", tz="UTC")),
        "tsns": pa.array([1, 2, 3, 4, 5, 6, 7], pa.timestamp("ns")),
        "dur": pa.array([datetime.timedelta(seconds=5)] * n, pa.duration("ms")),
        "iym": pa.array([pa.MonthDayNano([1, 2, 3])] * n, pa.month_day_nano_interval()),
        "list": pa.array(nulls([[1, 2], [], [3], [4, None], [5], [6, 7, 8], []]), pa.list_(pa.int32())),
        "llist": pa.array([[1]] * n, pa.large_list(pa.int64())),
        "fsl": pa.array([[1, 2]] * n, pa.list_(pa.int16(), 2)),
        "lv": pa.array([[1, 2], [3], [], None, [4], [5, 6], [7]], pa.list_view(pa.int32())),
        "st": pa.array(nulls([{"a": i, "b": str(i)} for i in range(n)]), pa.struct([("a", pa.int64()), ("b", pa.string())])),
        "map": pa.array(nulls([[("k", 1), ("l", 2)], [], [("m", 3)], [("n", 4)], [], [("o", 5)], [("p", 6)]]), pa.map_(pa.string(), pa.int64())),
        "dict": pa.array(nulls(["red", "green", "red", "blue", "green", "red", "red"])).dictionary_encode(),
        "su": pa.UnionArray.from_sparse(pa.array([0, 1, 0, 1, 0, 1, 0], pa.int8()), [pa.array([1, 2, 3, 4, 5, 6, 7]), pa.array(["a", "b", "c", "d", "e", "f", "g"])], ["i", "s"]),
        "du": pa.UnionArray.from_dense(pa.array([0, 1, 1, 0, 0, 1, 0], pa.int8()), pa.array([0, 0, 1, 1, 2, 2, 3], pa.int32()), [pa.array([10, 20, 30, 40]), pa.array(["x", "y", "z"])], ["i", "s"]),
        "ree": pa.RunEndEncodedArray.from_arrays([2, 5, 7], [10, 20, None]),
        "null": pa.nulls(n),
    }
    return pa.table(cols)


def shortest_float32(x):
    # the fewest digits that read back as the same float32 (what a float's text is)
    import struct
    want = struct.pack("<f", x)
    for p in range(1, 10):
        y = float("%.*g" % (p, x))
        if struct.pack("<f", y) == want:
            return y
    return x


def canon(v, t):
    if v is None:
        return None
    if pa.types.is_dictionary(t):
        return canon(v, t.value_type)
    if pa.types.is_run_end_encoded(t):
        return canon(v, t.value_type)
    if pa.types.is_union(t):
        return v
    if pa.types.is_boolean(t) or pa.types.is_integer(t) or pa.types.is_string(t) or pa.types.is_large_string(t) or pa.types.is_string_view(t):
        return v
    if pa.types.is_float32(t):
        return shortest_float32(float(v))
    if pa.types.is_floating(t):
        return float(v)
    if pa.types.is_binary(t) or pa.types.is_large_binary(t) or pa.types.is_fixed_size_binary(t) or pa.types.is_binary_view(t):
        return base64.b64encode(v).decode()
    if pa.types.is_decimal(t):
        return str(v)
    if pa.types.is_interval(t):
        return [v.months, v.days, v.nanoseconds]
    if pa.types.is_list(t) or pa.types.is_large_list(t) or pa.types.is_fixed_size_list(t) or pa.types.is_list_view(t):
        return [canon(x, t.value_type) for x in v]
    if pa.types.is_struct(t):
        return {t.field(i).name: canon(v[t.field(i).name], t.field(i).type) for i in range(t.num_fields)}
    if pa.types.is_map(t):
        return {k: canon(x, t.item_type) for k, x in v}
    return v


def temporal_ints(arr):
    t = arr.type
    if pa.types.is_date32(t) or pa.types.is_time32(t):
        return arr.cast(pa.int32()).to_pylist()
    if pa.types.is_date64(t) or pa.types.is_time64(t) or pa.types.is_timestamp(t) or pa.types.is_duration(t):
        return arr.cast(pa.int64()).to_pylist()
    return None


def fb_field(buf, table, slot):
    # a FlatBuffer table's field: its position, or None where absent
    vt = table - struct.unpack_from("<i", buf, table)[0]
    vt_len = struct.unpack_from("<H", buf, vt)[0]
    if 4 + 2 * slot >= vt_len:
        return None
    off = struct.unpack_from("<H", buf, vt + 4 + 2 * slot)[0]
    return table + off if off else None


def fb_deref(buf, pos):
    return pos + struct.unpack_from("<I", buf, pos)[0]


def union_ids(path, case, times=1, pad=0):
    # the stream's first message is the schema: continuation, length, the
    # Message (header 2 the Schema; its fields 1; a Field's type 3 and
    # children 5; the Union's typeIds 1)
    codes = {"noids": [0, 1], "extra": [5, 7, 9]}.get(case, [5, 7])
    codes = codes + [len(codes) + i if case == "noids" else 100 + i for i in range(pad)]
    rows = {"noids": [0, 1, 1, 0], "dup": [5, 5, 5, 5]}.get(case, [5, 7, 7, 5])
    types = pa.array(rows * times, pa.int8())
    if case == "dense":
        # each 4 rows the next two values of each child: offsets 2b 2b 2b+1 2b+1
        offsets = [2 * b + k for b in range(times) for k in (0, 0, 1, 1)]
        arr = pa.UnionArray.from_dense(types, pa.array(offsets, pa.int32()),
                                       [pa.array([10, 11] * times, pa.int64()), pa.array(["a", "b"] * times)] + [pa.nulls(0)] * pad,
                                       ["i", "s"] + ["p%d" % i for i in range(pad)], codes)
    else:
        children = [pa.array([10, 11, 12, 13] * times, pa.int64()), pa.array(["a", "b", "c", "d"] * times)]
        names = ["i", "s"]
        if case == "extra":
            children.append(pa.array([0, 0, 0, 0] * times, pa.int8()))
            names.append("x")
        children += [pa.nulls(4 * times)] * pad
        names += ["p%d" % i for i in range(pad)]
        arr = pa.UnionArray.from_sparse(types, children, names, codes)
    batch = pa.record_batch([arr], names=["u"])
    sink = pa.BufferOutputStream()
    w = ipc.new_stream(sink, batch.schema)
    w.write_batch(batch)
    w.close()
    data = bytearray(sink.getvalue().to_pybytes())
    root = 8 + struct.unpack_from("<I", data, 8)[0]
    schema = fb_deref(data, fb_field(data, root, 2))
    fields = fb_deref(data, fb_field(data, schema, 1))
    field = fb_deref(data, fields + 4)
    union = fb_deref(data, fb_field(data, field, 3))
    ids_slot = fb_field(data, union, 1)
    ids = fb_deref(data, ids_slot)

    def set_id(i, v):
        struct.pack_into("<i", data, ids + 4 + 4 * i, v)

    def set_rows(old, new):
        old, new = bytes(old * times), bytes(new * times)   # the rows' ids buffer, whole
        at = data.find(old, 8 + struct.unpack_from("<i", data, 4)[0])
        assert at > 0 and data.find(old, at + 1) < 0
        data[at:at + len(old)] = new

    if case == "noids":
        # the Union's vtable may be shared (the Schema's has the same
        # shape): a vtable of its own, of its mode alone, after the
        # message's FlatBuffer (8 bytes, the length kept a multiple of 8)
        meta = struct.unpack_from("<i", data, 4)[0]
        end = 8 + meta
        vt = union - struct.unpack_from("<i", data, union)[0]
        size, mode_at = struct.unpack_from("<H", data, vt + 2)[0], struct.unpack_from("<H", data, vt + 4)[0]
        data[end:end] = struct.pack("<HHH", 6, size, mode_at) + b"\0\0"
        struct.pack_into("<i", data, 4, meta + 8)
        struct.pack_into("<i", data, union, union - end)
    elif case == "dup":
        set_id(1, 5)
    elif case == "extra":
        set_id(2, 5)
        children = fb_deref(data, fb_field(data, field, 5))
        struct.pack_into("<I", data, children, 2 + pad)
    elif case == "negative":
        set_id(0, -3)
        set_rows([5, 7, 7, 5], [0xFD, 7, 7, 0xFD])
    elif case == "wide":
        set_id(1, 263)
    elif case == "noid":
        set_rows([5, 7, 7, 5], [5, 7, 6, 5])
    open(path, "wb").write(bytes(data))


def dump(path):
    data = open(path, "rb").read()
    if data[:6] == b"ARROW1":
        r = ipc.open_file(pa.py_buffer(data))
        batches = [r.get_batch(i) for i in range(r.num_record_batches)]
    else:
        batches = list(ipc.open_stream(pa.py_buffer(data)))
    for bi, b in enumerate(batches):
        for ci in range(b.num_columns):
            col = b.column(ci)
            ints = temporal_ints(col)
            values = ints if ints is not None else col.to_pylist()
            for ri, v in enumerate(values):
                out = v if ints is not None else canon(v, col.type)
                if isinstance(out, float) and out != out:
                    out = None
                print("%d %d %d\t%s" % (bi, ri, ci, json.dumps(out, ensure_ascii=False, separators=(",", ":"), sort_keys=False)))


if __name__ == "__main__":
    mode, path = sys.argv[1], sys.argv[2]
    if mode == "write":
        t = table()
        compression = None if sys.argv[4] == "none" else sys.argv[4]
        options = ipc.IpcWriteOptions(compression=compression)
        chunk = int(sys.argv[5]) if len(sys.argv) > 5 else 4
        with open(path, "wb") as f:
            w = ipc.new_file(f, t.schema, options=options) if sys.argv[3] == "file" else ipc.new_stream(f, t.schema, options=options)
            for b in t.to_batches(max_chunksize=chunk):
                w.write_batch(b)
            w.close()
    elif mode == "deltas":
        n = int(sys.argv[4])
        schema = pa.schema([("d", pa.dictionary(pa.int32(), pa.string()))])
        options = ipc.IpcWriteOptions(emit_dictionary_deltas=True)
        values = pa.array(["v%d" % i for i in range(n)], pa.string())
        with open(path, "wb") as f:
            w = ipc.new_file(f, schema, options=options) if sys.argv[3] == "file" else ipc.new_stream(f, schema, options=options)
            for i in range(n):
                arr = pa.DictionaryArray.from_arrays(pa.array([i], pa.int32()), values.slice(0, i + 1))
                w.write_batch(pa.record_batch([arr], schema=schema))
            w.close()
    elif mode == "dictcols":
        d = int(sys.argv[3])
        cols = [pa.DictionaryArray.from_arrays(pa.array([0], pa.int32()), pa.array(["x%d" % i], pa.string())) for i in range(d)]
        batch = pa.record_batch(cols, names=["c%d" % i for i in range(d)])
        with open(path, "wb") as f:
            w = ipc.new_stream(f, batch.schema)
            w.write_batch(batch)
            w.close()
    elif mode in ("relist", "relistbatch", "crosslist"):
        out = sys.argv[3]
        data = bytearray(open(path, "rb").read())
        flen = struct.unpack_from("<i", data, len(data) - 10)[0]
        fstart = len(data) - 10 - flen
        footer = bytearray(data[fstart:fstart + flen])
        root = struct.unpack_from("<I", footer, 0)[0]
        vt = root - struct.unpack_from("<i", footer, root)[0]

        def blocks_of(slot):   # Footer field 2: dictionaries, 3: record batches
            fpos = root + struct.unpack_from("<H", footer, vt + 4 + 2 * slot)[0]
            vec = fpos + struct.unpack_from("<I", footer, fpos)[0]
            count = struct.unpack_from("<I", footer, vec)[0]
            return fpos, [bytes(footer[vec + 4 + 24 * i:vec + 4 + 24 * (i + 1)]) for i in range(count)]

        slot = 3 if mode != "relist" else 2
        fpos, blocks = blocks_of(slot)
        if mode == "crosslist":
            blocks += [blocks_of(2)[1][0]]
        else:
            which, times = int(sys.argv[4]), int(sys.argv[5])
            blocks += [blocks[which]] * times
        while (len(footer) + 4) % 8:
            footer += b"\0"
        at = len(footer)
        footer += struct.pack("<I", len(blocks)) + b"".join(blocks)
        struct.pack_into("<I", footer, fpos, at - fpos)
        open(out, "wb").write(bytes(data[:fstart]) + bytes(footer) + struct.pack("<i", len(footer)) + b"ARROW1")
    elif mode == "zeros":
        n, codec = int(sys.argv[3]), sys.argv[4]
        t = pa.table({"z": pa.array([0] * n, pa.int64())})
        with open(path, "wb") as f:
            w = ipc.new_file(f, t.schema, options=ipc.IpcWriteOptions(compression=codec))
            w.write_batch(t.to_batches(max_chunksize=n)[0])
            w.close()
    elif mode == "nulls":
        cols, rows, codec = int(sys.argv[3]), int(sys.argv[4]), sys.argv[5]
        t = pa.table({"c%d" % i: pa.nulls(rows, pa.int64()) for i in range(cols)})
        with open(path, "wb") as f:
            w = ipc.new_file(f, t.schema, options=ipc.IpcWriteOptions(compression=codec))
            w.write_batch(t.to_batches(max_chunksize=rows)[0])
            w.close()
    elif mode == "bigscale":
        scales = [(128, 38, 2147483647), (128, 5, 100000), (256, 10, 77), (256, 10, 76), (128, 5, -64), (128, 5, -65), (128, 38, -2147483648)]
        values = [12345, -12345, 0]
        cols = []
        for ci, (bits, prec, scale) in enumerate(scales):
            t = pa.decimal128(prec, scale) if bits == 128 else pa.decimal256(prec, scale)
            raw = b"".join(v.to_bytes(bits // 8, "little", signed=True) for v in values)
            cols.append(pa.Array.from_buffers(t, len(values), [None, pa.py_buffer(raw)]))
            for ri, v in enumerate(values):
                d = decimal.Decimal((1 if v < 0 else 0, tuple(int(c) for c in str(abs(v))), -scale))
                print("%d %d\t%s\t%s" % (ci, ri, str(d), format(d, "f") if abs(scale) < 1000 else "-"))
        batch = pa.record_batch(cols, names=["c%d" % i for i in range(len(cols))])
        with open(path, "wb") as f:
            w = ipc.new_stream(f, batch.schema)
            w.write_batch(batch)
            w.close()
    elif mode == "rlebomb":
        import random
        cols, rows, scale = int(sys.argv[3]), int(sys.argv[4]), float(sys.argv[5])
        g = random.Random(1)
        t = pa.table({"c%d" % i: pa.array([g.getrandbits(63) for _ in range(rows)], pa.int64()) for i in range(cols)})
        with open(path, "wb") as f:
            w = ipc.new_file(f, t.schema, options=ipc.IpcWriteOptions(compression="zstd"))
            w.write_batch(t.to_batches(max_chunksize=rows)[0])
            w.close()
        data = bytearray(open(path, "rb").read())

        def frame_length(at):   # RFC 8878 3.1.1: the frame header, its blocks, the checksum
            fhd = data[at + 4]
            single = (fhd >> 5) & 1
            n = 5 + (0 if single else 1) + [0, 1, 2, 4][fhd & 3] + [1 if single else 0, 2, 4, 8][fhd >> 6]
            while True:
                h = data[at + n] | data[at + n + 1] << 8 | data[at + n + 2] << 16
                n += 3 + (1 if (h >> 1) & 3 == 1 else h >> 3)
                if h & 1:
                    return n + (4 if (fhd >> 2) & 1 else 0)

        at, frames = 0, 0
        while True:
            at = data.find(b"\x28\xb5\x2f\xfd", at)
            if at < 0:
                break
            n = frame_length(at)
            k, r = (n - 9) // 4, (n - 9) % 4
            # magic, no content size, a window of 2^17 (descriptor 0x38); k RLE blocks of 2^17 zeros; a last raw block of r
            frame = b"\x28\xb5\x2f\xfd\x00\x38" + (struct.pack("<I", (131072 << 3) | 2)[:3] + b"\x00") * k
            frame += struct.pack("<I", (r << 3) | 1)[:3] + b"\x00" * r
            assert len(frame) == n
            data[at:at + n] = frame
            struct.pack_into("<q", data, at - 8, int((k * 131072 + r) * scale))
            at += n
            frames += 1
        assert frames == cols
        open(path, "wb").write(bytes(data))
    elif mode == "wide":
        cols, rows = int(sys.argv[3]), int(sys.argv[4])
        batch = pa.record_batch([pa.array([0] * rows, pa.int8()) for _ in range(cols)], names=["c%d" % i for i in range(cols)])
        with open(path, "wb") as f:
            w = ipc.new_stream(f, batch.schema)
            w.write_batch(batch)
            w.close()
    elif mode == "nullflood":
        values, deltas = int(sys.argv[3]), int(sys.argv[4])
        all_values = pa.array([None] + [1] * (values - 1) + [None] * deltas, pa.int8())
        schema = pa.schema([("d", pa.dictionary(pa.int32(), pa.int8()))])
        options = ipc.IpcWriteOptions(emit_dictionary_deltas=True)
        with open(path, "wb") as f:
            w = ipc.new_stream(f, schema, options=options)
            for size in range(values, values + deltas + 1):
                arr = pa.DictionaryArray.from_arrays(pa.array([size - 1], pa.int32()), all_values.slice(0, size))
                w.write_batch(pa.record_batch([arr], schema=schema))
            w.close()
    elif mode == "nulldeltas":
        kind = sys.argv[3]
        if kind == "bool":
            values = [True, None, False, True, True, None, False, True, False, None, True, True, False]
            vtype = pa.bool_()
        else:
            values = ["v0", None, "v2", "v3", "v4", None, "v6", "v7", "v8", None, "v10", "v11", "v12"]
            vtype = pa.string()
        schema = pa.schema([("d", pa.dictionary(pa.int32(), vtype))])
        options = ipc.IpcWriteOptions(emit_dictionary_deltas=True)
        all_values = pa.array(values, vtype)
        with open(path, "wb") as f:
            w = ipc.new_stream(f, schema, options=options)
            for size in range(3, len(values) + 1):
                arr = pa.DictionaryArray.from_arrays(pa.array([size - 1, 0], pa.int32()), all_values.slice(0, size))
                w.write_batch(pa.record_batch([arr], schema=schema))
            w.close()
    elif mode == "badoffsets":
        ints = pa.array([1, 2, 3], pa.int64())
        strs = pa.Array.from_buffers(pa.string(), 3, [None, pa.py_buffer(struct.pack("<4i", 0, 5, 2, 6)), pa.py_buffer(b"abcdef")])
        batch = pa.record_batch([ints, strs], names=["n", "s"])
        with open(path, "wb") as f:
            w = ipc.new_stream(f, batch.schema)
            w.write_batch(batch)
            w.close()
    elif mode == "nullviews":
        big = 2**63 - 1
        views = pa.Array.from_buffers(pa.large_list_view(pa.int32()), 4,
                                      [pa.py_buffer(bytes([0b1001])), pa.py_buffer(struct.pack("<4q", 0, 1, big, 2)),
                                       pa.py_buffer(struct.pack("<4q", 2, big, big, 1))],
                                      null_count=2, children=[pa.array([1, 2, 3], pa.int32())])
        batch = pa.record_batch([views], names=["v"])
        with open(path, "wb") as f:
            w = ipc.new_stream(f, batch.schema)
            w.write_batch(batch)
            w.close()
    elif mode == "deltaovf":
        schema = pa.schema([("d", pa.dictionary(pa.int32(), pa.large_string()))])
        values = pa.array(["xx", "yyy", "a", "bb", "ccc"], pa.large_string())
        sink = pa.BufferOutputStream()
        w = ipc.new_stream(sink, schema, options=ipc.IpcWriteOptions(emit_dictionary_deltas=True))
        w.write_batch(pa.record_batch([pa.DictionaryArray.from_arrays(pa.array([0, 1], pa.int32()), values.slice(0, 2))], schema=schema))
        w.write_batch(pa.record_batch([pa.DictionaryArray.from_arrays(pa.array([0, 1, 2, 3, 4], pa.int32()), values)], schema=schema))
        w.close()
        data = bytearray(sink.getvalue().to_pybytes())
        offsets = struct.pack("<4q", 0, 1, 3, 6)
        if data.count(offsets) != 1:
            sys.exit("deltaovf: the delta's offsets not found once")
        at = data.index(offsets) + 16
        data[at:at + 8] = struct.pack("<q", 2**63 - 3)
        with open(path, "wb") as f:
            f.write(bytes(data))
    elif mode == "zerowidth":
        t = pa.table({
            "fsb0": pa.array([b"", b"", None, b"", b"", None, b""], pa.binary(0)),
            "fsl0": pa.array([[], None, [], [], None, [], []], pa.list_(pa.int32(), 0)),
            "fsl2b0": pa.array([[b"", b""], [b"", None], None, [b"", b""], [None, None], [b"", b""], None], pa.list_(pa.binary(0), 2)),
            "fsl0b0": pa.array([[], [], None, [], [], None, []], pa.list_(pa.binary(0), 0)),
            "dfsb0": pa.array([b"", None, b"", b"", None, b"", b""], pa.binary(0)).dictionary_encode(),
        })
        compression = None if sys.argv[4] == "none" else sys.argv[4]
        with open(path, "wb") as f:
            options = ipc.IpcWriteOptions(compression=compression)
            w = ipc.new_file(f, t.schema, options=options) if sys.argv[3] == "file" else ipc.new_stream(f, t.schema, options=options)
            for b in t.to_batches(max_chunksize=4):
                w.write_batch(b)
            w.close()
    elif mode == "zerodeltas":
        schema = pa.schema([("d", pa.dictionary(pa.int32(), pa.binary(0)))])
        values = pa.array([b"", None, b"", b"", b""], pa.binary(0))
        with open(path, "wb") as f:
            w = ipc.new_stream(f, schema, options=ipc.IpcWriteOptions(emit_dictionary_deltas=True))
            for size in range(1, len(values) + 1):
                arr = pa.DictionaryArray.from_arrays(pa.array([size - 1, 0], pa.int32()), values.slice(0, size))
                w.write_batch(pa.record_batch([arr], schema=schema))
            w.close()
    elif mode == "nulllist":
        # rows lists over one child of nulls: the first holds `items` of them,
        # the others none (a null child takes no byte of the body: module
        # review C3, a file of 546 bytes and a list of 2^26 - 2 nulls)
        items, rows = int(sys.argv[3]), int(sys.argv[4])
        offsets = pa.array([0] + [items] * rows, pa.int32())
        arr = pa.ListArray.from_arrays(offsets, pa.nulls(items))
        batch = pa.record_batch([arr], names=["l"])
        with open(path, "wb") as f:
            w = ipc.new_file(f, batch.schema)
            w.write_batch(batch)
            w.close()
    elif mode == "unions":
        # a stream of one sparse union column of k null branches (127 at
        # most: pyarrow's type codes are int8) and `rows` rows, the row i of
        # branch i % k (tests/office/peer_stores.cpp: the union's type ids)
        odd = len(sys.argv) > 5 and sys.argv[5] == "odd"
        k, rows = min(int(sys.argv[3]), 63 if odd else 127), int(sys.argv[4])
        codes = [2 * i + 1 if odd else i for i in range(k)]
        types = pa.array([codes[i % k] for i in range(rows)], pa.int8())
        arr = pa.UnionArray.from_sparse(types, [pa.nulls(rows) for _ in range(k)], None, codes)
        batch = pa.record_batch([arr], names=["u"])
        with open(path, "wb") as f:
            w = ipc.new_stream(f, batch.schema)
            w.write_batch(batch)
            w.close()
    elif mode == "smallunions":
        n, codes = int(sys.argv[3]), [0, 1] if sys.argv[4] == "id" else [3, 1]
        in_struct = len(sys.argv) > 5 and sys.argv[5] == "struct"
        rows = 1 if in_struct else 4

        def small(rows):
            return pa.UnionArray.from_sparse(pa.array([codes[i % 2] for i in range(rows)], pa.int8()),
                                             [pa.nulls(rows), pa.nulls(rows)], None, codes)

        if in_struct:
            batch = pa.record_batch([pa.StructArray.from_arrays([small(rows) for _ in range(n)], names=["u%d" % i for i in range(n)])], names=["s"])
        else:
            batch = pa.record_batch([small(rows) for _ in range(n)], names=["c%d" % i for i in range(n)])
        with open(path, "wb") as f:
            w = ipc.new_stream(f, batch.schema)
            w.write_batch(batch)
            w.close()
    elif mode == "deep":
        # a stream of one row of one column "items" of n lists nested through
        # structs, list<struct<items: list<struct<... list<int64>>>>>, one
        # element at each level and 42 at the bottom (n lists, n - 1 structs)
        n = int(sys.argv[3])
        t, v = pa.list_(pa.int64()), [42]
        for _ in range(n - 1):
            t = pa.list_(pa.struct([("items", t)]))
            v = [{"items": v}]
        batch = pa.record_batch([pa.array([v], type=t)], names=["items"])
        with open(path, "wb") as f:
            w = ipc.new_stream(f, batch.schema)
            w.write_batch(batch)
            w.close()
    elif mode == "structwide":
        # a stream of one row of one struct column of n int8 children
        n = int(sys.argv[3])
        arr = pa.StructArray.from_arrays([pa.array([0], pa.int8()) for _ in range(n)], names=["c%d" % i for i in range(n)])
        batch = pa.record_batch([arr], names=["s"])
        with open(path, "wb") as f:
            w = ipc.new_stream(f, batch.schema)
            w.write_batch(batch)
            w.close()
    elif mode == "views":
        # a stream of one utf8_view column of n rows of 40 bytes, each row's
        # bytes a data buffer of its own (n arrays concatenated)
        n = int(sys.argv[3])
        arr = pa.concat_arrays([pa.array(["%040d" % i], pa.string_view()) for i in range(n)])
        batch = pa.record_batch([arr], names=["v"])
        with open(path, "wb") as f:
            w = ipc.new_stream(f, batch.schema)
            w.write_batch(batch)
            w.close()
        print(len(arr.buffers()) - 2)
    elif mode == "unioncols":
        n = int(sys.argv[3])
        k = int(sys.argv[4]) if len(sys.argv) > 4 else 2
        cols = [pa.UnionArray.from_sparse(pa.array([0, 1, 0, 1], pa.int8()), [pa.nulls(4) for _ in range(k)]) for _ in range(n)]
        batch = pa.record_batch(cols, names=["u%d" % i for i in range(n)])
        with open(path, "wb") as f:
            w = ipc.new_stream(f, batch.schema)
            w.write_batch(batch)
            w.close()
    elif mode == "structcols":
        n = int(sys.argv[3])
        cols = [pa.StructArray.from_arrays([pa.array([0], pa.int8())], names=["c0"]) for _ in range(n)]
        batch = pa.record_batch(cols, names=["s%d" % i for i in range(n)])
        with open(path, "wb") as f:
            w = ipc.new_stream(f, batch.schema)
            w.write_batch(batch)
            w.close()
    elif mode == "batches":
        n, codec = int(sys.argv[3]), sys.argv[4]
        schema = pa.schema([("c", pa.int64())])
        opts = ipc.IpcWriteOptions(compression=None if codec == "none" else codec)
        with open(path, "wb") as f:
            w = ipc.new_file(f, schema, options=opts)
            for _ in range(n):
                w.write_batch(pa.record_batch([pa.nulls(1, pa.int64())], schema=schema))
            w.close()
    elif mode == "viewcols":
        n = int(sys.argv[3])
        cols = [pa.array(["%040d" % i], pa.string_view()) for i in range(n)]
        batch = pa.record_batch(cols, names=["v%d" % i for i in range(n)])
        with open(path, "wb") as f:
            w = ipc.new_stream(f, batch.schema)
            w.write_batch(batch)
            w.close()
    elif mode == "check":
        try:
            for b in ipc.open_stream(pa.py_buffer(open(path, "rb").read())):
                b.validate(full=True)
            print("valid")
        except Exception as e:
            print("refused: %s" % str(e).splitlines()[0])
    elif mode == "unionids":
        union_ids(path, sys.argv[3], int(sys.argv[4]) if len(sys.argv) > 4 else 1, int(sys.argv[5]) if len(sys.argv) > 5 else 0)
    elif mode == "dump":
        dump(path)
    elif mode == "schema":
        data = open(path, "rb").read()
        r = ipc.open_file(pa.py_buffer(data)) if data[:6] == b"ARROW1" else ipc.open_stream(pa.py_buffer(data))
        for f in r.schema:
            print("%s\t%s\t%s" % (f.name, f.type, f.nullable))
