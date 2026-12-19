[sgcl](../../README.md) › [compress](../README.md) › [zip](../zip.md) › [archive](README.md)

# sgcl::compress::zip::archive::from

```cpp
template<class B> requires req::declares<B, sgcl::family::bytes>
static expected<archive, error> from(const B& data) noexcept(noexcept(slice<const byte>(data)));       // (1)
template<class B> requires req::declares<B, sgcl::family::bytes>
static expected<archive, error> from(const B& data,                                                    // (2)
                                     const limits& l) noexcept(noexcept(slice<const byte>(data)));
template<class B> requires req::declares<B, sgcl::family::bytes>
static expected<archive, error> from(const B& data,                                                    // (3)
                                     const options& o) noexcept(noexcept(slice<const byte>(data)));
template<class B, class E> requires req::declares<B, sgcl::family::bytes>
static expected<archive, error> from(const expected<B, E>& data);                                      // (4)
template<class B, class E> requires req::declares<B, sgcl::family::bytes>
static expected<archive, error> from(const expected<B, E>& data, const limits& l);                     // (5)
template<class B, class E> requires req::declares<B, sgcl::family::bytes>
static expected<archive, error> from(const expected<B, E>& data, const options& o);                    // (6)
static expected<archive, error> from(span<const byte> data) noexcept;                                  // (7)
static expected<archive, error> from(span<const byte> data, const limits& l) noexcept;                 // (8)
static expected<archive, error> from(span<const byte> data, const options& o) noexcept;                // (9)
```

Opens an archive in memory: an upload, a resource, a response's body. The central directory is read as
[open](open.md) reads it from a file, and the entries are read from the bytes when they are asked for. The archive
keeps the bytes for its life.

1. The bytes of an object of the [bytes](../../core/family/bytes.md) family — a `slice<const byte>` (an
   [io::buffer](../../io/buffer/README.md)'s data), a `vector<byte>`, a `string`, a piece of one, a class of the
   program that declares it — kept with their owner, with the default [limits](../limits.md) and no password. The
   template takes a class whose `families` line lists the family, directly or through one that implies it (a text).
2. The same, with the limits given: `max_size` and `max_memory` bound the reads.
3. The same, with the [options](../zip-options.md)' password, copied as [open](open.md) copies it, and their limits
   of the reads, `max_size` (0: no bound) and `max_memory`.
4. An [expected](../../core/expected/README.md) of such an object, passed whole (`from(io::read_file(p))`),
   taken as its value: kept as the object of (1) is, with no `*` at the call; without a value,
   `bad_expected_access<E>` with the error's message.
5. The same, with the limits given, as (2).
6. The same, with the options, as (3).
7. Bytes without an owner, a [span](../../core/aliases.md) — a `std::vector<std::byte>`, a `std::array`, a buffer on
   the stack — copied once into a buffer the archive keeps, with the default limits and no password.
8. The same, with the limits given.
9. The same, with the options' password and limits.

- (1–9) The limits the archive is opened with are its reads' limits wherever a read gives none, as for
  [open](open.md).
- (1–9) An archive is bytes, so there is no form of text without an owner: a `string_view`, a literal and a
  `std::string` do not compile, and a `string` passes as a member of the family.

## How it works

(1–3) keep the object's own `as_slice()`: no copy, the archive holding the object the bytes lie in, so a piece keeps
its whole owner alive for as long as the archive lives, and a `vector<byte>` is shared, not a snapshot. A member
without an `as_slice()` of its own (an `array<byte, N>`, whose bytes lie inside it) is copied once, as a span is.
(4–6) are (1–3) on the value: `from(io::read_file(p))` makes one large allocation, the read, and no copy. (7–9) copy
the bytes once into a managed buffer the archive keeps. On an archive of 64 MiB, a `from` of a kept slice took about
2.1 µs and a `from` of a span about 4.7 ms, the copy.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes of the archive |
| `l` | the bounds of the reads ([limits](../limits.md)) |
| `o` | the password of the encrypted entries and the bounds of the reads ([options](../zip-options.md)) |

## Return value

The archive, or the [error](../error/README.md) as [open](open.md) gives it.

## Complexity

Linear in the size of the central directory; (7–9), and (1–6) for a member without an `as_slice()` of its own, linear
in the size of the bytes, their copy.

## Exceptions

- (1–3) What the `as_slice()` of a class of the program throws; none for the library's members.
- (4–6) What (1–3) throw; `bad_expected_access<E>` with the error's message when `data` holds no value.
- (7–9) None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

#include <vector>

using namespace sgcl;

int main() {
    io::buffer upload;
    compress::zip::writer w(upload);
    w.add("a.txt", string("first\n").as_span());
    w.add("b.txt", string("second\n").as_span());
    if (auto done = w.close(); !done) println("{}", done.error().message());

    auto a = compress::zip::archive::from(upload.data());  // kept, no copy
    for (auto& e : a->entries()) {
        print("{}: {}", e.name, string(slice<const byte>(*a->read(e))));
    }
    slice<const byte> made = upload.data();
    std::vector<std::byte> outside(made.begin(), made.end());
    auto copied = compress::zip::archive::from(outside);  // a span, copied once
    outside.clear();
    println("{} entries", copied->entries().size());
    println("{}", compress::zip::archive::from(slice<const byte>()).error().message());
}
```

Output:

```text
a.txt: first
b.txt: second
2 entries
offset 0: zip: not a zip file
```

## See also

- [open](open.md): an archive of a file
- [sgcl::compress::zip::archive](README.md)
