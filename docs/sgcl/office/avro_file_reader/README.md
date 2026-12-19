[sgcl](../../README.md) › [office](../README.md)

# sgcl::office::avro_file_reader

```cpp
#include <sgcl/office/avro_file.h>   // or <sgcl/office.h>

namespace sgcl::office {
    class avro_file_reader;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::office::avro_file_reader` reads an [Avro](https://avro.apache.org/docs/1.12.0/specification/) object
container file (`.avro`): its header — the magic, the metadata with the writer's [schema](schema.md) and the codec,
the sync marker — when it is opened, then its blocks of records one at a time, as values of a program's type
([read](read.md)), through a reader's schema too, or as json ([read_json](read_json.md)). Every codec of the format
is read: null, deflate, snappy, zstandard, bzip2, xz. fastavro, Java's Avro and Spark write what it reads.

## Rules

- A handle of one word: a copy shares the reader and its place in the file.
- **The empty handle.** A default-constructed reader holds none: every operation throws `std::logic_error`
  ("sgcl::office::avro_file_reader: an operation on an empty handle (default-constructed)") at the call,
  [read](read.md) and [read_json](read_json.md) too, before they give a record. A moved-from reader is the same
  reader, a move of the word being a copy; a reader is given to an empty one by an assignment.
- The records are read once, from one stream: a generator takes the file's next block when it has read its own,
  so a second generator of the same reader goes on where the first stopped, each gets whole blocks in the file's
  order, and together they give every record once; which blocks each gets follows the order of their steps.
- A datum's error (bytes the schema does not allow, a value the type or the reader's schema does not take) is the
  error `corrupt` with the datum's words and the block's place; a record past a limit (the
  [avro_options](../../encoding/avro_options.md)' or what the file's bytes let its records walk) is
  `limit_exceeded`.

## How it works

[open](open.md) reads the header whole (its metadata held to `max_bytes` and `max_items` of the
[avro_options](../../encoding/avro_options.md)). A block is then read into the reader's read buffer as its bytes
arrive — a managed buffer, read 64 KiB at least at a time and grown by doubling — its declared length believed only
as far as they do; a compressed block is decompressed into a buffer of its own, at most
`min(max_bytes, max(64 KiB, 1000 × its compressed bytes))`, and a `null` block's records stay where they arrived, in
the read buffer. A stream with only `async_read` is asked 32 KiB a read, not the buffer's room, since each read of it
takes a managed block of the request's size ([bounce](../../io/reader/read.md#how-it-works)): a block of 32 KiB at
most for each piece the stream gives, so the blocks grow with the file, not with the file times the room. The records
it declares are held to what its bytes can make: its bytes over the schema's least bytes
a record, or, for records of no bytes, 1024 in the file and one for each 8 bytes of its blocks so far. The records
are decoded from the block one at a time, where its bytes lie; the sync marker after each block is checked. Beyond
its reading and its decompression a block costs its generator a constant amount, to take it and give it back, and
nothing per record.

A block of no records — a count of 0, and with a codec a stream that decompresses to no bytes — is a block like
another, first, last or in a run of them, since the specification sets no least count for a block: a generator reads
no record from it and takes the next. The records end where the file's bytes end after a sync marker, never at an
empty block, so a file of only empty blocks gives no record and no error. An empty block costs its bytes read and its
sync marker checked — 18 bytes at least with the null codec (a count of 0, a size of 0, the 16-byte marker), with a
codec also its stream and one call of the decompressor — and keeps nothing: a run of n of them costs O(n) in their
bytes, and the reader's memory does not grow with it. A block whose count and bytes disagree is refused: a count of 0
with bytes left after the codec is `corrupt`; a count above 0 with no bytes is `corrupt` for a schema whose record
takes a byte at least, while records of no bytes (`"null"`, an empty record) are read, that many, within the bound
above; a block of no bytes at all under any codec but `null`, not even an empty stream, is `corrupt`.

The generator holds the bytes of the block it is in the middle of, so they stay as they are whatever another
generator of the same reader does: a codec's block is its decompressed buffer, which the reader lets go of once it
has handed it out; a `null` block keeps alive the read buffer it lies in. The read buffer lets go of what was taken
once more than a megabyte and more than half of it lies behind: it moves its unread tail down in place while no
generator holds a block of it — always so with one generator, which gives its block back before it asks for the
next — and otherwise copies the tail into a fresh buffer of the same capacity, the old one staying with the block
until the block is read, then left to the collector. A generator destroyed in the middle of a block gives its block
back at once; one the collector frees, held in an object that became garbage, gives it back in the sweep that
frees its frame. The reader so holds one block for each generator in the middle of one,
whatever the file's length: a codec's block of at most the bound above, a `null` block the read buffer it lies in.

What the records walk is bounded over the file, as one datum's is
([avro](../../encoding/avro/README.md#how-it-works)): at most 1024 values, the schema's free walk once and 16 a
byte of the blocks read so far, each record charged its root's whole walk, each block of an array or a map its
count times its item's walk, each union value its branch's; past it the record is `limit_exceeded`. A reading
through a reader's schema makes one plan of the two schemas' types for the file, each pair made and checked once when
a record first reaches it, so the records after the first cost their own bytes.

## Member functions

| Function | Description |
|---|---|
| [open](open.md) | a reader of a file, of a stream (static) |

#### Observers

| Function | Description |
|---|---|
| [schema](schema.md) | the writer's schema |
| [metadata](metadata.md) | the header's metadata |

#### Reading

| Function | Description |
|---|---|
| [read](read.md) | the records as values of a type |
| [read_json](read_json.md) | the records as json |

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

    auto r = office::avro_file_reader::open(file).value();
    for (auto& u : r.read<user>()) {
        println("{} {} {}", u->id, u->name, u->email.value_or("-"));
    }
}
```

Output:

```text
1 Ann ann@example.com
2 Bob -
```

## See also

- [avro_file_writer](../avro_file_writer/README.md)
- [read_avro](../read_avro.md)
- [encoding::avro](../../encoding/avro/README.md): one datum
- [sgcl::office](../README.md)
