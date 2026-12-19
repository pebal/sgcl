[sgcl](../../../README.md) › [hash](../../README.md) › [mixin](../README.md) › [hasher](README.md)

# sgcl::hash::mixin::hasher\<D\>::update

```cpp
void update(string_view text) noexcept;                // (1)
template<size_t N>
void update(const array<byte, N>& digest) noexcept;    // (2)
template<class S>
requires std::same_as<S, span<byte>>
void update(S bytes) noexcept;                         // (3)
```

Hashes a text, the digest of another hasher or a span of bytes the caller may write after what the hasher took
before, by handing its bytes to the class's own `update(span<const byte>)` ([crc32::update](../../crc32/update.md)
and the others) where they lie, with no string made and no owner copied.

1. A text, given as a [string_view](../../../core/aliases.md), which every text a program holds converts to: a
   [string](../../../core/string/README.md), a slice of one (a part of a string, a line of a reader) or of `char`,
   a `std::string`, a `std::string_view`, a literal, an array of `char`, a `char*` or a `const char*`, the last
   three up to their first NUL ([the rules](README.md#rules)). A text built per call (a document node, a class with
   `as_string()` alone) has no view: it goes in through its `as_string()`, written at the call. The text is hashed
   as its bytes, UTF-8 as they lie, without normalizing: two texts that read the same but are written differently
   hash differently, and [txt::hash_normalized](../../../txt/normalize.md) is the hash for that.
2. A digest, `array<byte, N>`, so that one hash goes into another.
3. A `span<byte>`, bytes the caller may write, passed on as read-only bytes. A `span<const byte>` is the class's own
   form, not the provider's: a form of it here would hide a class whose `update` takes another type.

The bytes of a `vector<byte>`, a slice of bytes, a [secret_bytes](../../../crypto/secret_bytes/README.md) and
whatever else a `span<const byte>` is made from go straight to the class's own `update`; an array of `uint8_t` through
`std::as_bytes`. A `vector<char>` is no text: its bytes go in as a `span<const byte>`. Go's `h.Write(p)` takes only
bytes, and its error is always nil; here nothing fails.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text to hash |
| `digest` | the digest of another hasher |
| `bytes` | the bytes to hash |

## Return value

None.

## Complexity

Linear in the number of bytes hashed; (1) of an array or a pointer also looks for the NUL.

## Exceptions

None.

## Notes

A text goes to the class's `update` as a span: two words, no barrier and no registration of the thread. That is
sound because the caller holds the text for the whole call and no hasher keeps the bytes after it; it matters because
a copy of the string's owner would cost a short key more than its hash.

## Example

```cpp
#include <sgcl/hash.h>
#include <sgcl/io.h>

#include <string>
#include <string_view>

using namespace sgcl;

int main() {
    hash::crc32 h;
    h.update("hello, ");
    h.update(string("world"));
    println("{:08x}", h.value());

    // an array of char and a literal end at their first NUL; a string_view keeps its length
    char buffer[16] = "abc";
    hash::crc32 a, b, c;
    a.update(buffer);
    b.update("abc\0def");
    c.update(std::string_view("abc\0def", 7));
    println("{} {}", a.value() == b.value(), b.value() == c.value());

    // a std::string hashes as the same characters do
    hash::crc32 d;
    d.update(std::string("abc"));
    println("{}", d.value() == a.value());

    // one hash into another
    hash::xxh3_64 outer;
    outer.update(h.digest());
    println("{:016x}", outer.value());
}
```

Output:

```text
ffab723a
true false
true
ef1cb5ed640b61b9
```

## See also

- [of](of.md): the hash of the same forms in one call
- [copy_from](copy_from.md): a stream read into the hasher
- [sgcl::hash::mixin::hasher\<D\>](README.md)
