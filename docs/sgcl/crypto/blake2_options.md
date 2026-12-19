[sgcl](../README.md) › [crypto](README.md)

# sgcl::crypto::blake2_options

```cpp
#include <sgcl/crypto/blake2.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto {
    struct blake2_options {
        secret_bytes key;
        slice<const byte> salt;
        slice<const byte> personalization;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

What a [BLAKE2 hasher](blake2b_512/README.md) is made with beyond its length: the parameters of RFC 7693's parameter
block that a program sets. A key makes the digest a MAC; a salt and a personalization make the digests of one input
differ by use, so that a digest computed for one purpose is never taken for another's. All three empty is the plain
hash.

The key is a secret of the options' own, a [secret_bytes](secret_bytes/README.md) set by name
(`.key = key.clone()`, `crypto::secret_bytes(s)` of a [secret](secret/README.md)`<N>`) and zeroed when the options go;
the options are move-only for it, and taken by `const&`. The salt and the personalization are not secrets: RFC 7693
(§2.8) makes them public parameters that tell instances of the hash apart. They are slices of bytes with their owner,
set as it is from a member of [family::bytes](../core/family/bytes.md) whose `as_slice()` is its own: a `string`, a
`vector<byte>`, a piece of a string (a slice of the same owner, no copy), a class of the program with its
`as_slice()`. A member without one — an `array<byte, N>`, an `inplace_vector<byte, N>`, a class with `as_span()`
alone — has its bytes copied into a buffer of their own by a construction spelled at the call,
`.salt = slice<const byte>(a)`. A literal or a buffer of the standard library has no owner: it is copied into a
`string` or a `vector` first.

## Rules

- **What the options keep**: the key, a secret of their own; the salt and the personalization keep their owners
  alive as long as the options live, so a piece of a string keeps the whole string. A hasher keeps none of the three:
  its constructor reads them once and keeps what they make of its state, so the options may go once the hasher is
  made, and one value of them serves any number of hashers.
- **Lengths**: a key longer than `max_key_size`, or a salt or a personalization longer than 16 bytes (BLAKE2s: 8), is
  a broken contract: `std::invalid_argument` from the hasher's [constructor](blake2b_512/blake2b_512.md) and from
  [of](blake2b_512/of.md)`(data, o)`. A shorter one is zero-padded to its field; an empty one, the default, is none.

## Member objects

| Member | Description |
|---|---|
| `key` | the secret key, up to `max_key_size` bytes: 64 for BLAKE2b, 32 for BLAKE2s; a secret of the options' own, set by name; empty, the default, for no key |
| `salt` | a salt of up to 16 bytes (BLAKE2s: 8), zero-padded to its field; a public parameter, a slice with its owner; empty by default |
| `personalization` | a personalization of up to 16 bytes (BLAKE2s: 8), zero-padded to its field, as Python's `hashlib` pads it; a public parameter, a slice with its owner; empty by default |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // one input, two uses: two digests that never meet
    const crypto::blake2_options signing{.personalization = string("MyApp v1 signing")};
    const crypto::blake2_options storage{.personalization = string("MyApp v1 storage")};
    println(encoding::hex::encode(crypto::blake2b_256::of("abc", signing)));
    println(encoding::hex::encode(crypto::blake2b_256::of("abc", storage)));
}
```

Output:

```text
e0a60f51a461a741eb461090ec687576dc6d29d4f6b1aec3765604bb49c99b56
e7905ec4bc82a9f02511d27403c1764d16762e590e65894ec3ff897df9e896b6
```

A personalization taken from a piece of a request: a slice of the request's string, no copy.

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    const string request("tenant=acme&doc=42");
    const crypto::blake2_options tenant{.personalization = request.substr(7, 4)};
    println(encoding::hex::encode(crypto::blake2b_256::of("doc 42", tenant)));
}
```

Output:

```text
6daaa53eccd24c315caa8d52c17330504800502227de4e4ea1291e13d6f367a4
```

## See also

- [blake2b_512](blake2b_512/README.md): the hashers that take them
- [secret_bytes](secret_bytes/README.md): the key's storage
- [The module](README.md)
