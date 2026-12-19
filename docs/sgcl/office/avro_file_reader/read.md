[sgcl](../../README.md) › [office](../README.md) › [avro_file_reader](README.md)

# sgcl::office::avro_file_reader::read

```cpp
template<class T>
generator<expected<T, error>> read(const mapper<T>& m = mapper<T>()) const;    // (1)
template<class T>
generator<expected<T, error>> read(const encoding::avro_schema& reader,        // (2)
                                   const mapper<T>& m = mapper<T>()) const;
```

The records, in order, as values of `T`, a block at a time:

1. By the writer's schema, as [avro::decode](../../encoding/avro/decode.md) reads one.
2. Through a reader's schema (schema resolution): a file of an older or newer schema read as the program's.

## How it works

The records are decoded from the block the reader holds, one at a time, as
[avro::decode](../../encoding/avro/decode.md) decodes a datum, but under one bound for the file: what they walk is
at most 1024 values, the schema's free walk once and 16 a byte of the blocks read so far, and records of no bytes at
most 1024 in the file and one for each 8 bytes of its blocks. (2) makes one plan of the writer's and the reader's
types for the file: each pair is made and checked once, when a record first reaches it (at most 16 steps a byte of
the two schemas' texts and 4096), and kept for the records after it.

The generator holds the bytes of the block it is reading — a codec's decompressed buffer, or the reader's read buffer
for a `null` block — so another generator of the same reader, a second `read` or a [read_json](read_json.md),
changes none of its records: each takes the file's next block when it has read its own, gets whole blocks in the
file's order, and together they give every record once; which blocks each gets follows the order of their steps.
Each generator in the middle of a block keeps that block in memory, a `null` one the read buffer it lies in
([How it works](README.md#how-it-works)). A block is decoded where its bytes lie and costs its generator a constant
amount, to take it and give it back, and nothing per record. A block of no records gives none, and the generator
takes the next: the records end where the file's bytes end after a sync marker, never at an empty block, and a run of
empty blocks costs their bytes and their sync markers, nothing kept.

## Parameters

| Parameter | Description |
|---|---|
| `reader` | the schema the records are read as |
| `m` | the entries and how they are set; `T`'s own by default |

## Return value

A generator of values, every record of every block to the end of the file, none from a block of no records; its
last element the [error](../error/README.md) when a block or a record failed, with the block (`"block 3"`):
`corrupt` for a record or a block the format does not allow, a sync marker that does not match, bytes left after a
block's records, more records than a block's bytes can hold, a value `T` or the reader's schema does not take; `limit_exceeded` past the
[avro_options](../../encoding/avro_options.md), past what the file's bytes let its records walk, past the
resolution's steps, past 128 levels or what the thread's stack holds; `io`.

## Complexity

Linear in the file and the schemas' texts.

## Exceptions

`std::logic_error` when the reader is an empty handle (default-constructed), at the call: no generator is made.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

struct user {
    string name;
    int64_t id = 0;
    optional<string> email;

    void describe(field_list& f) {
        f.add("name", name);
        f.add("id", id);
        f.add("email", email);
    }
};

int main() {
    auto schema = encoding::avro_schema::of<user>();

    io::buffer file;
    auto w = office::avro_file_writer::create(file, schema).value();
    w.write(user{"Ann", 1, "ann@example.com"});
    w.write(user{"Bob", 2, nullopt});
    if (auto done = w.close(); !done) println("{}", done.error().message());

    encoding::avro_schema names(R"({"type": "record", "name": "user",
                                     "fields": [{"name": "name", "type": "string"}]})");
    auto r = office::avro_file_reader::open(file).value();
    for (auto& u : r.read<user>(names)) {
        println("{} {}", u->name, u->id);
    }
}
```

Output:

```text
Ann 0
Bob 0
```

## See also

- [read_json](read_json.md)
- [read_avro](../read_avro.md)
- [sgcl::office::avro_file_reader](README.md)
