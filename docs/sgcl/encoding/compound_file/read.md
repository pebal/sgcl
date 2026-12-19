[sgcl](../../README.md) › [encoding](../README.md) › [compound_file](README.md)

# sgcl::encoding::compound_file::read

```cpp
static expected<compound_file, error> read(const req::declares<family::bytes> auto& file,            // (1)
                                           const limits& l = {}) noexcept;
template<class B, class E> requires req::declares<B, family::bytes>
static expected<compound_file, error> read(const expected<B, E>& file, const limits& l = {});        // (2)
static expected<compound_file, error> read(span<const byte> file, const limits& l = {}) noexcept;    // (3)
```

A compound file in memory: its header, allocation tables and directory read and checked now, its streams read from
the bytes when they are asked for. The compound file keeps the bytes while it and its readers are used, so nothing is
left for the caller to keep.

1. The bytes of an object of the bytes family ([family::bytes](../../core/family/bytes.md)) — a `vector<byte>`, a
   slice of bytes, a `string` — kept where they lie, through the object's own `as_slice()`, shared and never copied.
   A member whose provider derives `as_slice()` (an `array<byte, N>`) gives a copy of its bytes, made once.
2. An [expected](../../core/expected/README.md) of such an object, passed whole (`read(io::read_file(p))`), taken
   as its value: kept as the object of (1) is, with no `*` at the call; without a value, `bad_expected_access<E>`
   with the error's message.
3. The bytes of a [span](../../core/aliases.md), which has no owner (a `std::vector`, a `std::array`, a C array, a
   buffer of plain memory): copied once into a vector of the compound file's own, so the caller's memory may go as
   soon as the call returns.

## Parameters

| Parameter | Description |
|---|---|
| `file` | the file's bytes: (1) an object of the bytes family, kept; (2) an expected of one, its value kept; (3) a span, copied |
| `l` | the bounds of the reading ([compound_file_limits](../compound_file_limits.md)) |

## Return value

The compound file, or the [error](../error/README.md) with the offset where it was found: `errc::syntax` for a
signature, a byte order, a version, a sector size, a chain or a directory the format does not allow (a sector in two
chains, a chain that loops, a cycle in the directory, a name it forbids, two equal names in a storage);
`errc::unexpected_end` for a file shorter than its header, a sector past its end, a sector of the tables it ends
inside, a stream larger than the file or than its chain, a stream or the mini stream whose bytes up to its size the
file does not hold; `errc::limit_exceeded` for more entries than `l.max_entries` or storages nested past what the
directory's bytes allow.

## Complexity

- (1–2) Linear in the file's sectors, and n log n in its n entries.
- (3) The same, and a copy of the bytes.

## Exceptions

- (1), (3) None.
- (2) `bad_expected_access<E>` with the error's message when `file` holds no value.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::compound_file_writer w;
    w.add_stream("Contents", vector<byte>(from_range, string("hello").as_span()));
    vector<byte> bytes = w.to_bytes().value();

    auto file = encoding::compound_file::read(bytes);
    println("{} {}", file.has_value(), file->entries().size());
    println(encoding::compound_file::read(vector<byte>(100)).error().message());
    println(encoding::compound_file::read(vector<byte>(1024)).error().message());
}
```

Output:

```text
true 1
offset 0: compound file: shorter than its header
offset 0: compound file: no compound file signature
```

## See also

- [open](open.md): a file read when a stream is read
- [load](load.md): a file by its path
- [sgcl::encoding::compound_file](README.md)
