[sgcl](../../README.md) › [hash](../README.md) › [family](README.md)

# sgcl::hash::family::hasher

```cpp
#include <sgcl/hash/family.h>   // or <sgcl/hash.h>

namespace sgcl::hash::family {
    struct hasher;  // static digest_size, update(span<const byte>), value() const, digest() const, reset()
}
```

The family of the hashers: whatever takes bytes in, as they come, and gives a result of what it took at any time — a
checksum, a hash of a table, a cryptographic digest, a MAC of a fixed length — and declares the family in one line.
Its members are the twenty of this module, [adler32](../adler32/README.md), [crc](../crc/README.md),
[crc32](../crc32/README.md), [crc32c](../crc32c/README.md), [crc64](../crc64/README.md),
[crc64_iso](../crc64_iso/README.md), the six FNVs ([fnv32](../fnv32/README.md) and the rest),
[maphash](../maphash/README.md), [murmur3_32](../murmur3_32/README.md), [murmur3_128](../murmur3_128/README.md),
[siphash](../siphash/README.md), [xxh32](../xxh32/README.md), [xxh64](../xxh64/README.md),
[xxh3_64](../xxh3_64/README.md) and [xxh3_128](../xxh3_128/README.md), and nineteen of
[crypto](../../crypto/README.md): [sha1](../../crypto/sha1/README.md), [sha224 and
sha256](../../crypto/sha256/README.md), [sha384, sha512 and sha512_256](../../crypto/sha512/README.md), the four
[SHA-3 digests](../../crypto/sha3_256/README.md), the five [BLAKE2 digests](../../crypto/blake2b_512/README.md),
[blake3](../../crypto/blake3/README.md), [md5](../../crypto/md5/README.md), [hmac\<H\>](../../crypto/hmac/README.md)
and [aes_cmac](../../crypto/aes_cmac/README.md). It is Go's `hash.Hash`, asked for statically. The family is static:
a function over it takes the full class and calls its operations through its own type.

## Contract

What a function over `req::declares<hash::family::hasher> auto&` may call: `update` and `reset` on an object it may
change, `value` and `digest` on a `const` one, `digest_size` on the class.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `digest_size` | a static constant of the class, converting to `size_t` | the bytes of `digest()`: 4 for a CRC-32, 32 for SHA-256, 8 for [crc](../crc/README.md) of any width | required | — |
| `update(bytes)` | `update(span<const byte>)` | the bytes taken in after what came before; it never fails | required | linear in the bytes |
| `value()` | `value() const` | the result of everything so far in its natural type — `uint32_t`, `uint64_t`, `array<byte, N>`, murmur3_128's two halves — and the hasher goes on, as with Go's `Sum` | required | the member's, on its page |
| `digest()` | `digest() const`, every member's an `array<byte, digest_size>` | the same result as bytes, the most significant first, as Go's `Sum` writes it; murmur3_128's canonical bytes | required | as `value()` |
| `reset()` | `reset()` | the hasher as new; a member with a key, a seed or a model keeps it | required | constant |

The contract asks for no `noexcept`; every member of the library declares the four functions `noexcept`.

`block_size`, where a member has one, is its own and not the family's: [xxh3_64](../xxh3_64/README.md) has none.

## Implications

`hasher` implies nothing and is implied by nothing.

## Provider

[mixin::hasher\<D\>](../mixin/hasher/README.md) gives a member the rest of the common shape over the class's own
`update` of bytes: [update](../mixin/hasher/update.md) for text and the other forms bytes come in, each handed on
where it lies with no string made; [of](../mixin/hasher/of.md), the hash of data in one call, through the class's
own one-shot where it has one for a seed or a key; [copy_from](../mixin/hasher/copy_from.md), a stream read to its
end through one block of io's copy size; and [of_file](../mixin/hasher/of_file.md), a file read so. Every member of
the library derives it. It looks at no family, declares nothing, and a class may derive it without being a member:
[kmac128 and kmac256](../../crypto/kmac128/README.md) do.

## Value

None. Nothing in the library keeps a hasher whose type it does not know, and one would cost a short key more than
its hash: an `update` of 16 bytes into a crc32 is 6.2 ns as a static call and 7.5 ns through a table, and a value
could have no `of`, whose static call is 1.85 ns where a reset, an update and a digest through a table are 9.7 to
10.2 ns. Per buffer of 4 KiB, crc32 or sha256, the two are equal. A value comes with the first function of the
library that keeps "any hasher" past a call, with Go's shape, and the members do not change for it.

## The form of a function

- A function over any hasher takes the full class: `req::declares<hash::family::hasher> auto& h` where it updates
  one and `const req::declares<hash::family::hasher> auto& h` where it reads `h.value()` or `h.digest()`; a copy,
  `req::declares<hash::family::hasher> auto h`, where it hashes on a branch of its own; and a template parameter,
  `template<class H> requires req::declares<H, hash::family::hasher>`, where it makes its own `H`. The class's own
  members run, a static call, inline where they are, and nothing is made at the call.
- A function that uses the provider's forms, `of` or `copy_from`, asks for them in its own `requires`: a member of
  the family need not derive the provider.
- A test checks membership with `static_assert(req::declares<T, hash::family::hasher>)`, and its negation for a
  type outside the family: a class of the program with the five members and no line, one with the line and no
  `digest_size`, [kmac256](../../crypto/kmac128/README.md), [shake128](../../crypto/shake256/README.md),
  [aes_gcm](../../crypto/aes_gcm/README.md).

## A class of the program

A class joins by the line, `using families = sgcl::families<hash::family::hasher>;`, and the five members of the
contract's shape; every function of the form above takes it then. It derives
[mixin::hasher](../mixin/hasher/README.md) for the text forms, `of`, `copy_from` and `of_file`, and names the
provider's `update` beside its own, `using hasher::update;`.

## Satisfied by

- the twenty hashers of this module and the nineteen of crypto above;
- a class with the line and the five members, with or without the provider.

Not by [kmac128 and kmac256](../../crypto/kmac128/README.md): the length of a KMAC's tag is chosen at run time, so
it has no `digest_size`, its `value()` is a `vector<byte>` and it has no default constructor; it derives the
provider for the text forms of `update` and for `copy_from`, and is no hasher, as
[shake128 and shake256](../../crypto/shake256/README.md), whose output has no fixed length, are not. Not by
[rendezvous](../rendezvous/README.md) or [ring](../ring/README.md), nor by a class with the same members and no
line, nor by one with the line and a member missing.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any hasher, written to
void feed(req::declares<hash::family::hasher> auto& h, const vector<string>& lines) {
    for (const string& line : lines) {
        h.update(line);
    }
}

// Any hasher, read: the size of its digest and the digest in hexadecimal
void show(const req::declares<hash::family::hasher> auto& h) {
    println("{} {}", h.digest_size, encoding::hex::encode(h.digest()));
}

int main() {
    vector<string> lines = {"first line\n", "second line\n"};
    hash::crc32 crc;
    crypto::sha256 sha;
    feed(crc, lines);
    feed(sha, lines);
    show(crc);
    show(sha);
    println("{} {}", req::declares<crypto::kmac256, hash::family::hasher>,
            req::declares<hash::ring, hash::family::hasher>);
}
```

Output:

```text
4 5d455a2c
32 c2097f55f01fc297fc7f4acf21438123e06e4d409a818524428534e850642f4f
false false
```

A class of the program, with the line, the contract and the provider, and a function that makes its own hasher:

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

// The program's hasher: the line, the contract, and the provider for the text forms and of()
struct sum8 : hash::mixin::hasher<sum8> {
    using families = sgcl::families<hash::family::hasher>;
    static constexpr size_t digest_size = 1;
    using hasher::update;
    void update(span<const byte> data) noexcept {
        for (byte b : data) {
            s = uint8_t(s + uint8_t(b));
        }
    }
    uint8_t value() const noexcept { return s; }
    array<byte, 1> digest() const noexcept { return {byte(s)}; }
    void reset() noexcept { s = 0; }
    uint8_t s = 0;
};

// Any hasher, made here: the full class as a template parameter
template<class H> requires req::declares<H, hash::family::hasher>
string hex_digest(const string& text) {
    H h;
    h.update(text);
    return encoding::hex::encode(h.digest());
}

int main() {
    println("{}", unsigned(sum8::of("abc")));
    println("{}", hex_digest<hash::crc32>("abc"));
    println("{}", hex_digest<crypto::sha256>("abc").substr(0, 16));
    println("{} {}", req::declares<sum8, hash::family::hasher>,
            req::declares<crypto::aes_gcm, hash::family::hasher>);
}
```

Output:

```text
38
352441c2
ba7816bf8f01cfea
true false
```

## See also

- [The families of hash](README.md)
- [mixin::hasher](../mixin/hasher/README.md): the provider, the text forms, `of`, `copy_from` and `of_file`
- [consistent_hash](consistent_hash.md): the other family of hash
- [req::declares](../../core/req/declares.md)
