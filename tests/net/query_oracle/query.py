# The application/x-www-form-urlencoded oracle of Python's standard library
# (urllib.parse) for tests/net/query_oracle.cpp: run, never read.
#
#   query.py parse FILE    each line the hex of a text; prints, a line each,
#                          parse_qsl's pairs (keep_blank_values: an empty
#                          value kept; the text decoded as UTF-8 with
#                          errors='replace', the defaults) as "HEXNAME=HEXVALUE"
#                          joined by ","; "-" for none
#   query.py encode FILE   each line pairs as parse prints them ("-" none);
#                          prints, a line each, the hex of urlencode's text
#                          of those pairs, their bytes as they are
import sys
from urllib.parse import parse_qsl, urlencode


def pairs_of(line):
    line = line.strip()
    if line == "-" or not line:
        return []
    out = []
    for p in line.split(","):
        k, v = p.split("=")
        out.append((bytes.fromhex(k), bytes.fromhex(v)))
    return out


def main():
    mode, path = sys.argv[1], sys.argv[2]
    with open(path) as f:
        lines = f.read().splitlines()
    for line in lines:
        if mode == "parse":
            text = bytes.fromhex(line.strip()).decode("latin-1")
            got = parse_qsl(text, keep_blank_values=True)
            print(",".join(k.encode("utf-8").hex() + "=" + v.encode("utf-8").hex() for k, v in got) or "-")
        else:
            print(urlencode(pairs_of(line)).encode("ascii").hex() or "-")


main()
