[sgcl](../../README.md) › [office](../README.md)

# sgcl::office::avro_file_writer

```cpp
#include <sgcl/office/avro_file.h>   // or <sgcl/office.h>

namespace sgcl::office {
    class avro_file_writer;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::office::avro_file_writer` writes an Avro object container file record by record: the header (the magic, the
schema, the codec, a random sync marker), then the records gathered into blocks of
[avro_write_options](../avro_write_options.md)`::block_bytes`, each compressed by the codec and followed by the sync
marker. Records come as values of a program's type ([write](write.md)) or as json ([write_json](write_json.md)).

## Rules

- A handle of one word: a copy shares the writer.
- **The empty handle.** A default-constructed writer holds none: every operation throws `std::logic_error`
  ("sgcl::office::avro_file_writer: an operation on an empty handle (default-constructed)") at the call. A moved-from
  writer is the same writer, a move of the word being a copy; a writer is given to an empty one by an assignment.
- A writer not [closed](close.md) leaves its last block unwritten.
- The sync marker is random, so two files of the same records differ in it.

## How it works

A record is encoded into the block being gathered; when the block reaches `block_bytes` it is compressed and written
with its count, its size and the sync marker. The writer holds one block and the codec's state, whatever the file's
length. The block is counted plain memory, at most `block_bytes` (64 KiB unless set) and one record: the collector's
trigger counts it as it counts managed pages, so writers let go of unclosed bring the collection that takes their
blocks. Between blocks it keeps room for twice `block_bytes`, and at least 128 KiB (twice 64 KiB) for a smaller
`block_bytes`; a record past that gives its room back at the block's end. [close](close.md) and the first error give it
back whole.

## Member functions

| Function | Description |
|---|---|
| [create](create.md) | a writer of a file, of a stream (static) |

#### Writing

| Function | Description |
|---|---|
| [write](write.md) | a value as a record |
| [write_json](write_json.md) | a json as a record |
| [close](close.md) | the last block written |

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

    office::avro_write_options zstd{.codec = office::avro_codec::zstd};
    auto w = office::avro_file_writer::create("users.avro", schema, zstd).value();
    int64_t id = 0;
    for (auto name : {"Ann", "Bob", "Cy"}) {
        w.write(user{name, ++id, nullopt});
    }
    println(w.close().has_value());
    println(office::read_avro<user>("users.avro")->size());
}
```

Output:

```text
true
3
```

## See also

- [avro_file_reader](../avro_file_reader/README.md)
- [write_avro](../write_avro.md)
- [sgcl::office](../README.md)
