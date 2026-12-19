[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md)

# sgcl::crypto::age::reader

```cpp
#include <sgcl/crypto/age.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::age {
    class reader final : public io::mixin::reader<reader> {
    public:
        using families = sgcl::families<io::family::closer, io::family::reader>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::age::reader` is a stream that decrypts an [age](../age.md) file as it is read from another stream:
the header is read and the file key unwrapped at the first read, then each chunk is read, its tag checked and its
plaintext handed out. A member of [io::family::reader](../../io/family/reader.md) and
[io::family::closer](../../io/family/closer.md) that an `io::reader` holds: `io::copy` decrypts a file of any size in
a few chunks of memory — its own block, a chunk's sealed bytes and its plaintext, and the chunk the thread lends to
the read ([How it works](#how-it-works)). It is a handle of one word, as io's streams are: its copies are one reader.

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **What it hands out is authentic**: a chunk's plaintext only after its tag; a file damaged or cut short fails the
  read that reaches the damage, with the error's code the crypto module's ([errc::authentication](../errc.md),
  [errc::malformed](../errc.md)) in the `io::error`. A program that must not act on part of a file reads it to its
  end before it acts.
- **A failure is kept**: the first error the reader meets, a failure of the file or an error of the stream under it,
  every later read returns it and reads nothing; the identity, the passphrase and the key are let go of at it.
- **Close it when it is left early.** A reader left before the end of its file — never read, or read in part — keeps
  the identity's clone or the passphrase, or the payload key, and its buffers until the sweep collects its state;
  [close](close.md) lets go of them at once. `close` leaves the stream under it open: the reader did not open it.
  After it, every read answers `io::errc::closed`.
- **A handle.** A reader is one word, a tracked word to the stream's state: a copy is the same reader, with one
  position and one error, so what one copy hands out the other does not ([operator==](operator_cmp.md) says whether
  two are one). A moved-from reader is the same reader, a move of the word being a copy. A stream made of one
  (`io::reader in = r;`, `io::copy`) binds the state, so the handle may go first.
- **The empty handle.** A default-constructed reader holds none (`!r`): `operator bool` and `==` work on it, and
  every other operation, those of [io::mixin::reader](../../io/mixin/reader/README.md) included, throws
  `std::logic_error` ("sgcl::crypto::age::reader: an operation on an empty handle (default-constructed)") at the
  call, an async form before its task is made; an `io::reader` made of it is an empty value. A reader is given to it
  by an assignment. An empty `in` is refused at the construction with `std::invalid_argument`.
- **On a thread too**: a reader on a thread's stack may be read by `r.async_read(s).wait()`. The task holds the
  reader's state, never the handle, so the worker that runs it writes nothing into that stack.
- One thread or task at a time, as on any stream.

## How it works

Making a reader makes one managed state, under a kilobyte (928 bytes), which holds the stream under it and a clone
of the identity (or a copy of the passphrase), and nothing else: no buffer, nothing read, about 0.15 µs. Each
operation reaches the state through the handle's one word, its test for an empty handle one comparison of that word
with null; an async form hands the state to its task.

[read](read.md) reads the stream under it a chunk at a time, 64 KiB and its tag, into a buffer the thread lends.
The header and the nonce are read in place from the first piece the stream gives when they come whole in it, as a
file's do; else their bytes wait in a buffer of the state until they are whole, at most the header's mebibyte and a
read. Each chunk's sealed bytes gather in the opener's buffer, at most a chunk, its tag and a byte, and open into the
plaintext buffer, which holds what is not yet handed out, at most a chunk. The first [async_read](read.md) makes a
block of 32 KiB, which its read's slice holds across the wait and which the stream keeps to its end. Every one of
them, and the list of the header's stanzas the identity is tried against, is managed memory, which the collector's
trigger counts, grown by doubling up to its bound.

The buffers are freed at the read that answers the end (0) or the error, not at the one that hands out the last
byte: a program that reads exactly the plaintext's length keeps them until that read, its close or the sweep. The
plaintext buffer's block is zeroed whole wherever it is let go of — at that read, at [close](close.md), in the sweep,
and when it grows, the old block zeroed as it is copied — once a stream, at most 128 KiB (the block that holds a
chunk is two pages of 64 KB, and its whole room is zeroed): while the reader lives, the
chunk handed out last lies in its block until the next is written over it, and no block it lets go of holds any
plaintext. What it hands out goes into the program's own buffer, which stays the program's: the reader zeroes none of
it. [close](close.md) frees the buffers at once. A reader left before its end and not closed keeps them until the
sweep collects its state, which zeroes the plaintext block then; the collector counts them, so
many such readers do not pile up: 16 000 readers of a 1 MiB file, each dropped after one byte, peak at 13–15 MB,
where buffers it did not count reached about 500 MB. The price is paid by a stream read to its end, whose buffers
wait for the sweep instead of going back at once: 1 150 streams of 1 MiB a second peak at 29–31 MB where buffers
freed at once peak at 21 MB, a bound a longer run keeps (26 MB over 2 s); the time is the same.

The secrets go as soon as their work ends: the clone of the identity and the copy of the passphrase when the header
is read, or at the failure before it; the file key is zeroed as the header's reading ends; the payload key when the
stream reaches its end, fails (the file or the stream under it) or is closed. A reader left before its end and not
closed keeps the clone or the passphrase (never read) or the payload key (read in part) until the sweep, which
zeroes them then.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](age-reader.md) | a reader that holds none, a reader of a file for an identity over a stream, or a copy that shares the stream |
| `(destructor)` | drops the handle; the state is left to the collector |
| `operator=` | the handle of another reader: both share its stream |
| [with_passphrase](with_passphrase.md) | a reader of a file under a passphrase (static) |

#### Input

| Function | Description |
|---|---|
| [read, async_read](read.md) | the next plaintext |
| [close, async_close](close.md) | ends the reader's work: its keys and buffers let go of |

#### Observers

| Function | Description |
|---|---|
| [operator bool](operator_bool.md) | whether the handle holds a reader |

#### From io::mixin::reader

The forms every reader has ([io::mixin::reader](../../io/mixin/reader/README.md)), over the reader's own `read`.

| Function | Description |
|---|---|
| [read_full, async_read_full](../../io/mixin/reader/read_full.md) | the whole buffer |
| [read_all, async_read_all](../../io/mixin/reader/read_all.md) | everything to the end, into a `vector<byte>` |
| [read_all_text, async_read_all_text](../../io/mixin/reader/read_all_text.md) | everything to the end, into a `string` |
| [copy_to, async_copy_to](../../io/mixin/reader/copy_to.md) | everything to the end into a writer |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two handles share one reader |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto id = crypto::age::identity::generate();
    io::buffer file(crypto::age::encrypt(string("streamed back").as_span(), id.to_recipient()));
    crypto::age::reader r(file, id);
    println("{}", r.read_all_text().value());
}
```

Output:

```text
streamed back
```

## See also

- [age::writer](../age-writer/README.md): the other way
- [age::decrypt](../age-decrypt.md): data in memory
- [sgcl::crypto::age](../age.md)
