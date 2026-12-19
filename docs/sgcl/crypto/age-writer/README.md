[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md)

# sgcl::crypto::age::writer

```cpp
#include <sgcl/crypto/age.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::age {
    class writer final : public io::mixin::writer<writer> {
    public:
        using families = sgcl::families<io::family::closer, io::family::writer>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::age::writer` is a stream that encrypts what is written to it into an [age](../age.md) file on
another stream: the header and the nonce go out at the first write, a chunk of 64 KiB is sealed and written each time
more than one waits, and [close](close.md) seals the last one. It is a stream of the [io](../../io/README.md) module, a
member of [io::family::writer](../../io/family/writer.md) and [io::family::closer](../../io/family/closer.md) that an
`io::writer` holds, so `io::copy` encrypts a file of any size in a few chunks of memory — its own block, the
plaintext of the chunk not yet sealed and at most two sealed chunks waiting to go out ([How it works](#how-it-works)).
It is a handle of one word, as io's streams are: its copies are one writer.

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **Close it.** The last chunk is the proof of the file's end: a file whose writer was not closed does not decrypt.
  `close` leaves the stream under it open.
- **Where the keys and the plaintext live**: the file key is made and zeroed within the construction; the payload
  key and the writer's buffer of plaintext — the chunk not yet sealed and, in the same block, the chunk sealed from
  it last — live in the writer's state until [close](close.md), or the first error of the stream under it, lets go of
  them, zeroed. A block the buffer grows out of is zeroed as it grows. A writer never closed keeps them until the
  sweep collects its state, which zeroes them then. What the program writes from is its own: the writer zeroes
  none of it.
- **Writes are all or an error, and the first error is kept**: a write of the stream under it that fails fails this
  write; every later write returns that error and writes nothing, `close` returns it too and marks the writer
  closed, and [last_error](last_error.md) shows it. The file is not to be finished.
- **A handle.** A writer is one word, a tracked word to the stream's state: a copy is the same writer, with one
  stream and one sealer, so what the copies write goes into one file in the order written and a close through one
  closes all ([operator==](operator_cmp.md) says whether two are one). A moved-from writer is the same writer, a move
  of the word being a copy. A stream made of one (`io::writer out = w;`, `io::copy`) binds the state, so the handle
  may go first.
- **The empty handle.** A default-constructed writer holds none (`!w`): `operator bool` and `==` work on it, and
  every other operation, those of [io::mixin::writer](../../io/mixin/writer/README.md) included, throws
  `std::logic_error` ("sgcl::crypto::age::writer: an operation on an empty handle (default-constructed)") at the
  call, an async form before its task is made; an `io::writer` made of it is an empty value. A writer is given to it
  by an assignment. An empty `out` is refused at the construction with `std::invalid_argument`.
- **On a thread too**: a writer on a thread's stack may be written by `w.async_write(d).wait()`. The task holds the
  writer's state, never the handle, so the worker that runs it writes nothing into that stack.
- One thread or task at a time, as on any stream.

## How it works

Making a writer costs its header — a stanza a recipient (an X25519 agreement, an RSA encryption, or scrypt under a
passphrase) and the header's MAC — and one managed state of 176 bytes, which holds the stream under it, the sealer
and the bytes waiting to go out. Each operation reaches the state through the handle's one word, its test for an
empty handle one comparison of that word with null; an async form hands the state to its task.

The sealer keeps only the plaintext that waits past a write, at most a chunk. A [write](write.md) completes the
chunk it holds and seals it there, seals every whole chunk after it known not to be the last straight from the bytes
written, without a copy, and copies the rest in; the sealed chunks go into the buffer of the bytes that wait to go
out and are written to the stream under it. The plaintext never moves in its block: the chunk sealed last stays there
until the next is written over it, and the whole block is zeroed where the writer lets it go (close, the first error,
the sweep) and when it grows, the old block zeroed as it is copied — at most 128 KiB once a stream (the block that
holds a chunk is two pages of 64 KB, and its whole room is zeroed), the smaller blocks of its growth besides. The
synchronous write does so in pieces of two chunks, each written before the next is sealed: the
buffer is reserved exactly for what a piece seals, never doubled — a stream makes it at most twice, a block of one
sealed chunk for the first piece that seals one and a block of two for the first that seals two (the header with
the first) — and keeps it for every later write, whatever its length, so the stream under it sees writes of at most
two sealed chunks; a write that seals nothing makes none. The task's form hands the buffer, a write's worth of
chunks, to the stream under it whole, without a copy, and starts a new one. Both buffers are managed memory, which
the collector's trigger counts; the sealer's grows by doubling up to its bound, and the task's form's is sized once
for its write; [close](close.md) and the first error of the stream under it free them. A writer left before its
close keeps them until the sweep collects its state. A long stream written in writes of 1 MiB peaks at about 8.4 MB
(7.5 MB in writes of 128 KiB), and 1 MiB streams written one after another at about 18 MB, where buffers freed at
once peak at 16 to 18 MB; the time is the same.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](age-writer.md) | a writer that holds none, a writer to recipients over a stream, or a copy that shares the stream |
| `(destructor)` | drops the handle; the state is left to the collector, and nothing is written |
| `operator=` | the handle of another writer: both share its stream |
| [with_passphrase](with_passphrase.md) | a writer under a passphrase (static) |

#### Output

| Function | Description |
|---|---|
| [write, async_write](write.md) | encrypts bytes in |
| [close, async_close](close.md) | the last chunk out |

#### Observers

| Function | Description |
|---|---|
| [last_error](last_error.md) | the first error of the stream under it, kept |
| [operator bool](operator_bool.md) | whether the handle holds a writer |

#### From io::mixin::writer

The forms every writer has ([io::mixin::writer](../../io/mixin/writer/README.md)), beside the writer's own `write`.

| Function | Description |
|---|---|
| [write, async_write](../../io/mixin/writer/write.md) | text, a byte |
| [copy_from, async_copy_from](../../io/mixin/writer/copy_from.md) | a stream read to its end into the writer |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two handles share one writer |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto id = crypto::age::identity::generate();
    io::buffer file;
    crypto::age::writer w(file, id.to_recipient());
    w.write("first line\n");
    w.write("second line\n");
    if (auto done = w.close(); !done) println("{}", done.error().message());
    println("{}", string(crypto::age::decrypt(file.data(), id).value()));
}
```

Output:

```text
first line
second line

```

## See also

- [age::reader](../age-reader/README.md): the other way
- [age::encrypt](../age-encrypt.md): data in memory
- [sgcl::crypto::age](../age.md)
