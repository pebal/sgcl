# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# The Avro oracle of tests/encoding/avro.cpp (fastavro, run as a program from
# the scratch venv ~/Programming/oracles/venv-g14, python3 -I). Arguments
# are files (schema JSON, datum in Avro's JSON encoding, bytes as hex):
#
#   avro_oracle.py canonical <schema>                  the Parsing Canonical Form, then CRC-64-AVRO (hex, as fastavro gives it)
#   avro_oracle.py encode <schema> <datum.json>        the datum's binary encoding, hex
#   avro_oracle.py decode <schema> <hex>               the binary datum in the JSON encoding
#   avro_oracle.py resolve <writer> <reader> <hex>     read with the reader's schema, in its JSON encoding
#   avro_oracle.py again <schema> <hex>                the binary datum read and written again, hex
import io
import json
import sys

import fastavro
import fastavro.schema


def schema(path):
    with open(path) as f:
        return fastavro.parse_schema(json.load(f))


def from_json(s, path):
    with open(path) as f:
        return next(iter(fastavro.json_reader(f, s)))


def to_json(s, record):
    out = io.StringIO()
    fastavro.json_writer(out, s, [record])
    return out.getvalue().strip()


if __name__ == "__main__":
    mode = sys.argv[1]
    if mode == "canonical":
        s = schema(sys.argv[2])
        c = fastavro.schema.to_parsing_canonical_form(s)
        print(c)
        print(fastavro.schema.fingerprint(c, "CRC-64-AVRO"))
    elif mode == "encode":
        s = schema(sys.argv[2])
        b = io.BytesIO()
        fastavro.schemaless_writer(b, s, from_json(s, sys.argv[3]))
        print(b.getvalue().hex())
    elif mode == "decode":
        s = schema(sys.argv[2])
        data = bytes.fromhex(open(sys.argv[3]).read().strip())
        print(to_json(s, fastavro.schemaless_reader(io.BytesIO(data), s)))
    elif mode == "again":
        s = schema(sys.argv[2])
        data = bytes.fromhex(open(sys.argv[3]).read().strip())
        b = io.BytesIO()
        fastavro.schemaless_writer(b, s, fastavro.schemaless_reader(io.BytesIO(data), s))
        print(b.getvalue().hex())
    elif mode == "resolve":
        w = schema(sys.argv[2])
        r = schema(sys.argv[3])
        data = bytes.fromhex(open(sys.argv[4]).read().strip())
        print(to_json(r, fastavro.schemaless_reader(io.BytesIO(data), w, r)))
