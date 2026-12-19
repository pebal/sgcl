[sgcl](../../README.md) › [crypto](../README.md) › [aes_cmac](README.md)

# sgcl::crypto::aes_cmac::verify

```cpp
[[nodiscard]] bool verify(span<const byte> tag) const noexcept;
```

Checks whether `tag` is the tag of the message so far: what a received tag is checked with, never `==`. The two are
compared in constant time ([constant_time](../constant_time/README.md)), so the time a check takes does not tell an attacker
how many leading bytes of a forgery were right; the tag computed for the comparison is zeroed before it returns. A tag
of another length than 16 is false, and so is every tag on an object moved from: its key schedule is zeroed, and the
tag it would give is one anyone can compute from the message alone. The MAC goes on, as after [value](value.md).

## Parameters

| Parameter | Description |
|---|---|
| `tag` | the tag received |

## Return value

`true` when `tag` is the tag of the message, `false` otherwise. `[[nodiscard]]`: a check whose result is dropped was
never made.

## Complexity

Constant: the tag computed and compared in a time that depends on the length alone.

## Exceptions

None.

## Notes

A protocol whose tag is cut short (LoRaWAN's MIC is the first 4 bytes) compares the first bytes of [value](value.md) by [constant_time::equal](../constant_time/equal.md).

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<byte> key = encoding::hex::decode("2b7e151628aed2a6abf7158809cf4f3c").value();
    vector<byte> tag = encoding::hex::decode("070a16b46b4d4144f79bdd9dd04a287c").value();
    crypto::aes_cmac mac(key);
    mac.update(encoding::hex::decode("6bc1bee22e409f96e93d7e117393172a").value());
    println("{}", mac.verify(tag));
    tag[15] ^= byte(1);
    println("{}", mac.verify(tag));
}
```

Output:

```text
true
false
```

## See also

- [value](value.md): the tag itself
- [constant_time](../constant_time/README.md): the comparison it makes
- [sgcl::crypto::aes_cmac](README.md)
