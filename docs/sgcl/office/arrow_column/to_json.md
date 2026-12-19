[sgcl](../../README.md) › [office](../README.md) › [arrow_column](README.md)

# sgcl::office::arrow_column::to_json

```cpp
expected<encoding::json, error> to_json(uint64_t i) const;
```

The value of row `i` as a [json](../../encoding/json/README.md): numbers, texts and booleans as themselves, a null
as null; binary as base64; a decimal as its text (in scientific form past 76 places or 64 zeros, as Python's
`str(Decimal)` writes it); a date, a time, a timestamp or a duration as its number of units; a list as an array,
a struct and a map as objects; a dictionary-encoded value as its dictionary's; a union's as its branch's.

## How it works

The value is made by an explicit stack, not by recursion, so a column nested to any depth the reader allows is made
on any thread's stack; each part (a value, an array's or an object's close) is a step. A decimal's text is at most
about 45 bytes in scientific form, whatever its scale.

Two bounds keep what a value makes in proportion to the bytes its batch holds. What a batch read from a file holds:
its message as the file stores it (metadata and body), and what decompression added to that, at most 16 times those
bytes; each dictionary message the batch uses the same way, each once. A file written without compression
([arrow_writer](../arrow_writer/README.md)'s default) holds what it takes; a batch made by
[record_batch::of](../record_batch/of.md) holds the buffers made of its values. A column of compressible padding
beside the value raises neither bound, since at most 16 times its stored bytes count.

A value makes at most 64 parts a byte its batch holds, 4096 at least. The parts are counted before a list's items, a
struct's fields, a map's entries, a union's branch, a run's value or a dictionary's value are put on the stack, so
nothing is made for a value past it. The bound is by the bytes because a type may take no byte a value: the items of a
list of type null. A list of a million nulls takes a few bytes of a file and would make a million parts; past the
bound it is `limit_exceeded`, `"batch: to_json: a value past 64 parts a byte its batch holds"`, however small the
batch. Why 64: over pyarrow's files without compression (2026-11-06) the densest encodings make at most 8 parts a byte
held (a list of booleans, a bit a value; a list of structs of a boolean and an int8 2.4; a list of int8 1.0; of
dictionary values 0.25), and [arrow_writer](../arrow_writer/README.md)'s own files 0.003: 64 leaves eight times the
densest. A compressed file holds less than it decompresses to, so a value packed tight in it may pass: one row of a
list of about a million items, compressed hard (booleans under LZ4 or Zstandard; int8, int8 of nulls, structs of a
boolean and an int8, dictionary values under Zstandard), is refused, while under LZ4 the densest of them read makes 32
parts a byte held. The two older nets stay: more than 2^26 parts in all, or a list of more than 2^26 items, is
`limit_exceeded` too.

A part has no size of its own, so the bytes of text the leaves make have a bound beside it: at most 64 bytes a byte
the batch holds, 64 KiB at least. Charged, before the leaf is made: a text's bytes (utf8, large_utf8, utf8_view), a
binary's base64 (4 bytes for every 3), a decimal's text — each at every reference to it, so a dictionary's string
referenced 400 times counts 400 times. That is the case it refuses: a list of references to one long string. Measured
over pyarrow's files of one row of a list of references to a dictionary of one string of 1 MiB (2026-11-06): without
compression the file takes 1 049 482 bytes, nearly all of them held, and 64 references are made, 65 refused; under LZ4
the file takes 5346 bytes, and 2 references are made, 16 refused; under Zstandard it takes 1082 bytes, and one
reference is refused. Past it the value is `limit_exceeded`,
`"batch: to_json: a value past 64 bytes of text a byte its batch holds"`. Why 64: over pyarrow's files (2026-11-06)
the densest text a value read made was 51.8 bytes a byte held (one row of a list of 10 000 int8 references to 20
categories of 30 characters, under Zstandard; 46.5 under LZ4, 27.2 without compression); 2000 references to strings of
100 characters 44 to 45 under each; categorical, plain text, binary and view columns 0.003 at most, a list of every
text of a batch 0.94, arrow_writer's own files 0.007 at most. 64 is 1.2 times the densest read, and it admits a value
of references to strings of 64 bytes on average through an int8 index, 256 through an int32 one, of a file without
compression; 10 000 references to strings of 100 characters are refused under each.

No option changes either figure. A value past them is read through the column's own accessors —
[dictionary](dictionary.md), [range](range.md), [child](child.md), [is_null](is_null.md), [text](text.md) and the
typed spans — which view the values where they lie and make nothing, or from the file written without compression,
which holds what it decompresses to.

## Parameters

| Parameter | Description |
|---|---|
| `i` | the row |

## Return value

The value, or the [error](../error/README.md) `limit_exceeded` for a value of more parts than 64 a byte its batch
holds (4096 at least), of more bytes of text than 64 a byte its batch holds (64 KiB at least), of more than 2^26
parts, or a list of more than 2^26 items.

## Complexity

Linear in the value made.

## Exceptions

- `std::logic_error` when the column is an empty handle (default-constructed).
- `std::out_of_range` for `i` past [size](size.md).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

struct reading {
    string station;
    double celsius = 0;
    optional<int> wind;
    vector<int> hours;

    void describe(field_list& f) {
        f.add("station", station);
        f.add("celsius", celsius);
        f.add("wind", wind);
        f.add("hours", hours);
    }
};

int main() {
    vector<reading> readings = {{"Oslo", -3.5, 4, {6, 12}}, {"Rome", 14.25, nullopt, {}},
                                {"Lima", 19, 11, {9}}};
    auto batch = office::record_batch::of(readings).value();

    for (int c : range(int(batch.column_count()))) {
        println("{}: {}", batch.schema()[c].name, batch.column(c)->to_json(0)->to_string());
    }
}
```

Output:

```text
station: "Oslo"
celsius: -3.5
wind: 4
hours: [6,12]
```

## See also

- [encoding::json](../../encoding/json/README.md)
- [sgcl::office::arrow_column](README.md)
