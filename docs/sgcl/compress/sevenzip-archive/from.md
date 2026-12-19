[sgcl](../../README.md) › [compress](../README.md) › [sevenzip](../sevenzip.md) › [archive](README.md)

# sgcl::compress::sevenzip::archive::from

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

Opens an archive in memory, as [open](open.md) opens one of a file. The archive keeps the bytes for its life; an
archive in memory is decoded on the thread or the worker that reads it.

1. The bytes of an object of the [bytes](../../core/family/bytes.md) family — a `slice<const byte>` (an
   [io::buffer](../../io/buffer/README.md)'s data), a `vector<byte>`, a `string`, a piece of one, a class of the
   program that declares it — kept with their owner, with the default [limits](../limits.md) and no password. The
   template takes a class whose `families` line lists the family, directly or through one that implies it (a text).
2. The same, with the limits given.
3. The same, with the password and the limits of the [options](../sevenzip-options.md).
4. An [expected](../../core/expected/README.md) of such an object, passed whole (`from(io::read_file(p))`),
   taken as its value: kept as the object of (1) is, with no `*` at the call; without a value,
   `bad_expected_access<E>` with the error's message.
5. The same, with the limits given, as (2).
6. The same, with the options, as (3).
7. Bytes without an owner, a [span](../../core/aliases.md) — a `std::vector<std::byte>`, a `std::array`, a buffer on
   the stack — copied once into a buffer the archive keeps, with the default limits and no password.
8. The same, with the limits given.
9. The same, with the password and the limits of the options.

- (1–9) The limits the archive is opened with are its reads' limits wherever a read gives none, as for
  [open](open.md).
- (1–9) An archive is bytes, so there is no form of text without an owner: a `string_view`, a literal and a
  `std::string` do not compile, and a `string` passes as a member of the family.

## How it works

(1–3) keep the object's own `as_slice()`: no copy, the archive holding the object the bytes lie in, so a piece keeps
its whole owner alive for as long as the archive lives, and a `vector<byte>` is shared, not a snapshot. A member
without an `as_slice()` of its own (an `array<byte, N>`, whose bytes lie inside it) is copied once, as a span is.
(4–6) are (1–3) on the value: `from(io::read_file(p))` makes one large allocation, the read, and no copy. (7–9) copy
the bytes once into a managed buffer the archive keeps, a cost linear in the archive's size.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes of the archive |
| `l` | the bounds of the header and of the reads |
| `o` | the password and the limits |

## Return value

The archive, or the [error](../error/README.md) as [open](open.md) gives it.

## Complexity

Linear in the size of the header; (7–9), and (1–6) for a member without an `as_slice()` of its own, linear in the
size of the bytes, their copy.

## Exceptions

- (1–3) What the `as_slice()` of a class of the program throws; none for the library's members.
- (4–6) What (1–3) throw; `bad_expected_access<E>` with the error's message when `data` holds no value.
- (7–9) None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>
#include <sgcl/time.h>

#include <vector>

using namespace sgcl;

int main() {
    compress::sevenzip::entry_info info;  // a fixed time: the same bytes every run
    info.modified = time::datetime::from_unix(1790000000, time::zone::utc());
    io::buffer upload;
    compress::sevenzip::writer w(upload);
    w.add("a.txt", string("first\n").as_span(), info);
    w.add("b.txt", string("second\n").as_span(), info);
    if (auto done = w.close(); !done) println("{}", done.error().message());

    auto a = compress::sevenzip::archive::from(upload.data());  // kept, no copy
    println("{} entries", a->entries().size());
    slice<const byte> made = upload.data();
    std::vector<std::byte> outside(made.begin(), made.end());
    auto copied = compress::sevenzip::archive::from(outside);  // a span, copied once
    println("{} entries", copied->entries().size());
    auto few = compress::sevenzip::archive::from(upload.data(), {.max_entries = 1});
    println("{}", few.error().message());
}
```

Output:

```text
2 entries
2 entries
offset 153: 7z: more entries than the limit allows
```

## See also

- [open](open.md)
- [sgcl::compress::sevenzip::archive](README.md)
