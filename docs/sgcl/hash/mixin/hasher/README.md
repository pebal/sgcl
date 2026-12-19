[sgcl](../../../README.md) › [hash](../../README.md) › [mixin](../README.md)

# sgcl::hash::mixin::hasher\<D\>

```cpp
#include <sgcl/hash/mixin/hasher.h>   // or <sgcl/hash.h>

namespace sgcl::hash::mixin {
    template<class D>
    class hasher;
}
```

`sgcl::hash::mixin::hasher<D>` is the provider of [family::hasher](../../family/hasher.md), the shape every hasher
shares, over one primitive of the class that derives it: `D::update(span<const byte>)`, which takes bytes in
and never fails. The provider gives the rest, the same for every algorithm, so that a reader learns it once:
[update](update.md) for text and for the other forms bytes come in, [of](of.md), the hash of data in one call,
[copy_from](copy_from.md), a stream read to its end into the hasher, and [of_file](of_file.md), the hash of a whole
file. The class gives what only it knows, the contract of the family: `digest_size`, `value()`, `digest()` and
`reset()`; `block_size`, where it has one, is its own.

Every hasher of this module derives it, and so does every digest of [crypto](../../../crypto/README.md) (`sha256`,
`sha3_256`, `hmac<sha256>`…). The class declares the family in its own `families` line; the provider declares
nothing, so a class may derive it for its forms without being a member, as [kmac128 and
kmac256](../../../crypto/kmac128/README.md) do. It is what Go's interface `hash.Hash` is (with `hash.Hash32` and
`hash.Hash64`), made static: no virtual function and no state of its own.

## Rules

- **What the class gives.** `D` names itself as the argument (`class crc32 : public hash::mixin::hasher<crc32>`),
  declares [family::hasher](../../family/hasher.md) in its own line, and has `update` for bytes, `value`, `digest`,
  `reset` and `digest_size`. The provider reaches the class through `self()`, a cast of itself to `D`. The
  [Example](#example) is one, `xor8`, in full.
- **The class's own method hides the provider's** by ordinary lookup: its own `update` of bytes hides the
  provider's forms, so it names them beside it with `using hasher::update;`, and an `of` of its own replaces the
  provider's, as [hmac](../../../crypto/hmac/README.md)'s `of(data, key)` does.
- **A text through its view.** [update](update.md) takes a text in one form, `update(string_view)`, and
  [of](of.md) takes one as it does: a string, a slice of one and a `std::string` give their characters where they
  lie; a literal, an array of `char` and a `char*` or `const char*` are read as a `std::string_view` reads them, to their
  first NUL. A literal with a NUL inside is cut there, and an array must hold one: an array without a NUL is read
  past its end. A text with a NUL inside goes in as a `std::string_view` with its length, or as bytes.
- **`value()`** is the result in its natural type: `uint32_t` or `uint64_t` where it fits a number,
  `array<byte, 16>` for 128 bits. It ends nothing: `update` may go on after it, as with Go's `Sum`.
- **`digest()`** is the result as bytes, the most significant first, as Go's `Sum` writes it, for code that takes
  any hasher. A format that stores a checksum the other way round (gzip, zip and xz do) writes `value()` in its own
  order.
- **`digest_size` and `block_size`** are the sizes Go calls `Size` and `BlockSize` and Python `digest_size` and
  `block_size`, static constants of the class.
- **A seed or a key.** A class whose hash takes an argument gives `of` that argument after the data by declaring a
  one-shot of its own, a private static `_of(span<const byte> data, arguments...)`, and making the provider
  its friend. `of(data, arguments...)` then calls it with the bytes of whatever form the data came in, with no
  hasher made, and `of` with an argument exists for no other class. [xxh3_64](../../xxh3_64/README.md),
  [xxh3_128](../../xxh3_128/README.md), [xxh32](../../xxh32/README.md), [xxh64](../../xxh64/README.md),
  [maphash](../../maphash/README.md) and [siphash](../../siphash/README.md) are made so; `siphash` declares no `_of`
  without a key and cannot be made without one, so `siphash::of(data)` and `siphash::of_file(path)` do not compile.
- **`of_file` is the class's own.** `of_file` and `async_of_file` are templates whose one parameter defaults to `D`
  and must be `D`: `crc32::of_file(path)` hashes with a crc32, and `crc32::of_file<adler32>(path)` does not compile.
  The result is named where the class is complete; the address of the form is `&crc32::of_file<>`.
- **A plain value.** A hasher of the module is trivially copyable, with no pointer inside and nothing for the
  collector: it lives on a stack, in a field, in a managed object. A copy is a branch, Go's `Clone`: a common
  prefix hashed once, then two ways.
- **An empty base.** The class keeps its size and its layout. The provider's default constructor is public, its
  copy constructor and assignment protected: it is copied only with its class, never taken by value apart from it.
- **Not a writer.** A hasher is not an [io::writer](../../../io/writer/README.md): a writer holds its object
  through the collector and calls it through a table, which an update of a few bytes would pay for on every call.
  `copy_from` is the bridge to streams instead.
- **Nothing allocates** but `async_copy_from`, which takes a managed block of io's copy size for the task, and
  `of_file` and `async_of_file`, which open the file as io does.
- **Everything is `noexcept`** but `copy_from` and `of_file`, which read through a stream or a file and pass on
  what a read throws, and `of` with the arguments of a one-shot that throws ([crc](../../crc/README.md)'s, for a
  model out of its range); a failure of the stream or the file is an `expected`, never an exception.
- **The name of the module.** A file with both `using namespace std;` and `using namespace sgcl;` that writes a
  bare `hash<int>` finds the namespace `sgcl::hash` beside the template `std::hash` and is ambiguous;
  `std::hash<int>` is not, and the pages of this module use `sgcl` alone.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

### From code written for Go

| With Go | With sgcl::hash |
|---|---|
| `hash.Hash`, `hash.Hash32`, `hash.Hash64` | a member of [family::hasher](../../family/hasher.md), taken as its page says: a value with `update`, `value`, `digest`, `reset`; not a writer, `copy_from` reads a stream |
| `h.Write(p)` | `h.update(p)`: bytes or text; never fails |
| `h.Sum32()`, `h.Sum64()` | `h.value()`, in the natural type; `array<byte, 16>` for 128 bits |
| `h.Sum(nil)` | `h.digest()`, the same big-endian bytes as Go's |
| `h.Reset()`, `h.Size()`, `h.BlockSize()` | `h.reset()`, `digest_size`, `block_size` |
| `Clone` (`hash.Cloner`) | a copy |
| `io.Copy(h, r)` | `h.copy_from(r)`, `co_await h.async_copy_from(r)`: any stream, a file, a connection, a lambda |
| `MarshalBinary`, `UnmarshalBinary` | a copy within the process; across processes `resume(v)` of the CRCs, Adler-32 and the FNVs, whose state is their value |

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The hasher that derives the provider and names itself as the argument (`class crc32 : public hash::mixin::hasher<crc32>`). It declares [family::hasher](../../family/hasher.md) in its own line and has `update(span<const byte>)`, `value()`, `digest()`, `reset()` and `digest_size`. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | public and default; the copy constructor and the assignment protected |

#### Hashing

| Function | Description |
|---|---|
| [update](update.md) | hashes a text, a digest or a span of bytes the caller may write |
| [copy_from, async_copy_from](copy_from.md) | hashes a stream to its end |

#### One call

| Function | Description |
|---|---|
| [of](of.md) | the hash of bytes or a text in one call (static) |
| [of_file, async_of_file](of_file.md) | the hash of a whole file (static) |

## Example

```cpp
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

class xor8 : public hash::mixin::hasher<xor8> {
public:
    using families = sgcl::families<hash::family::hasher>;
    using hasher::update;

    static constexpr size_t digest_size = 1;
    static constexpr size_t block_size = 1;

    void update(span<const byte> data) noexcept {
        for (auto b : data) {
            _x ^= uint8_t(b);
        }
    }

    uint8_t value() const noexcept {
        return _x;
    }

    array<byte, 1> digest() const noexcept {
        return {byte(_x)};
    }

    void reset() noexcept {
        _x = 0;
    }

private:
    uint8_t _x = 0;
};

int main() {
    println("{:02x}", xor8::of("abc"));  // the provider's one-shot form
    xor8 h;
    h.update("abc");  // the provider's form for text, over the class's update of bytes
    println("{:02x} {}", h.value(), h.digest().size());
}
```

Output:

```text
60
60 1
```

## See also

- [family::hasher](../../family/hasher.md): what `D` declares and has, and what a function over any member takes
- [crc32](../../crc32/README.md), [xxh3_64](../../xxh3_64/README.md), [siphash](../../siphash/README.md): hashers that
  derive it
- [req::declares](../../../core/req/declares.md): how a function takes a member and a test checks one
- [the mixins of hash](../README.md)
