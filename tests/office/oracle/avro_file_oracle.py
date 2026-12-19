# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# The Avro container oracle of tests/office (fastavro, run as a program from
# the scratch venv ~/Programming/oracles/venv-g14, python3 -I):
#
#   avro_file_oracle.py write <schema.json> <records.jsonl> <codec> <out> [block]
#        the records (one a line, Avro's JSON encoding) as a container file
#   avro_file_oracle.py read <file>
#        the codec, the metadata a user gave (key=value), then every record
#        in the JSON encoding, one a line (no line for a file of no record)
import io
import json
import sys

import fastavro


if __name__ == "__main__":
    mode = sys.argv[1]
    if mode == "write":
        with open(sys.argv[2]) as f:
            s = fastavro.parse_schema(json.load(f))
        with open(sys.argv[3]) as f:
            records = list(fastavro.json_reader(f, s))
        block = int(sys.argv[6]) if len(sys.argv) > 6 else 16000
        with open(sys.argv[5], "wb") as out:
            fastavro.writer(out, s, records, codec=sys.argv[4], sync_interval=block, metadata={"made.by": "fastavro"})
    elif mode == "read":
        with open(sys.argv[2], "rb") as f:
            r = fastavro.reader(f)
            print(r.codec)
            for k, v in sorted(r.metadata.items()):
                if not k.startswith("avro."):
                    print("%s=%s" % (k, v))
            records = list(r)
            if records:   # fastavro's JSON writer raises on no records; a file of none prints no line
                out = io.StringIO()
                fastavro.json_writer(out, r.writer_schema, records)
                print(out.getvalue().strip())
