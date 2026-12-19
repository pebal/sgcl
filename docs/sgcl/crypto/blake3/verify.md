[sgcl](../../README.md) › [crypto](../README.md) › [blake3](README.md)

# sgcl::crypto::blake3::verify

```cpp
[[nodiscard]] bool verify(span<const byte> tag) const noexcept;          // (1)
[[nodiscard]] bool verify(span<const byte> tag, size_t length) const;    // (2)
```

Checks a tag against the output over the input so far — with a key, the MAC: what a received tag is checked with,
never `==`.

1. Whether `tag` is the 32-byte output, the length of the reference's keyed hash and of [value](value.md). A tag of
   any other length is `false`, as with [hmac](../hmac/README.md), [aes_cmac](../aes_cmac/README.md), BLAKE2 and KMAC:
   a received tag passed as given must not choose its own strength, and a tag of one byte would pass one forgery in
   256.
2. Whether `tag` is the first `length` bytes of the output, for a protocol that fixes another length, from 1 to 64
   bytes: `false` when `tag` is not `length` bytes long.

- (1–2) The bytes are compared in constant time ([constant_time](../constant_time/README.md)) and the output computed
  for the comparison is zeroed before the call returns. The hasher goes on.

## Parameters

| Parameter | Description |
|---|---|
| `tag` | the tag received |
| `length` | the length of a tag the protocol fixes, 1 to 64 bytes |

## Return value

`true` when `tag` is the output of the length asked, `false` otherwise. `[[nodiscard]]`: a check whose result is
dropped was never made, and the compiler says so.

## Complexity

As [value](value.md), and the comparison in a time that depends only on the length.

## Exceptions

- (1) None.
- (2) `std::invalid_argument` for a `length` of 0 or past 64, a mistake of the program; the hasher is unchanged.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<byte> key(32);
    for (int i : range(32)) {
        key[i] = byte(i);
    }
    vector<byte> tag = encoding::hex::decode("0978071f9c601ec34611813742454dd142c63ffb2cacac65a20b38253323bb00");
    crypto::blake3 mac(key);
    mac.update("message");
    println("{}", mac.verify(tag));
    // a protocol that sends 16 bytes says so
    println("{}", mac.verify(span<const byte>(tag.data(), 16)));
    println("{}", mac.verify(span<const byte>(tag.data(), 16), 16));
    tag[0] ^= byte(1);
    println("{}", mac.verify(tag));
}
```

Output:

```text
true
false
true
false
```

## See also

- [value](value.md): the tag itself
- [constant_time](../constant_time/README.md): the comparison it makes
- [sgcl::crypto::blake3](README.md)
