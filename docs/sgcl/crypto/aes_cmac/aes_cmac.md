[sgcl](../../README.md) › [crypto](../README.md) › [aes_cmac](README.md)

# sgcl::crypto::aes_cmac::aes_cmac

```cpp
explicit aes_cmac(span<const byte> key);    // (1)
aes_cmac(aes_cmac&& other) noexcept;        // (2)
aes_cmac(const aes_cmac&) = delete;         // (3)
```

1. Sets up `key`, AES-128, AES-192 or AES-256 by its length, and the subkeys K1 and K2 of RFC 4493 §2.3: a MAC of
   no message yet. The path, the processor's instructions or the portable code, is chosen here, from the processor
   alone.
2. Takes the key and the message so far of `other` over; `other` is overwritten with zeros and holds no key, its
   `key_size()` 0, and its `clone()` throws `logic_error`.
3. The key is not copied by accident: a copy of a secret is asked for by name, [clone](clone.md).

## Parameters

| Parameter | Description |
|---|---|
| `key` | 16, 24 or 32 bytes |
| `other` | the MAC whose key and message are taken over |

## Complexity

Constant: the key schedule and one block encrypted for the subkeys.

## Exceptions

- (1) `invalid_argument` when `key` is not 16, 24 or 32 bytes.
- (2) None.

## Notes

The constructor is for a key whose length the program itself fixes; a key read from a file or a message goes through [from_key](from_key.md).

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<byte> key = encoding::hex::decode("2b7e151628aed2a6abf7158809cf4f3c").value();
    crypto::aes_cmac mac(key);
    println(encoding::hex::encode(mac.value()));  // RFC 4493, example 1: the empty message

    crypto::aes_cmac taken = std::move(mac);
    println("{} {}", mac.key_size(), taken.key_size());
    try {
        crypto::aes_cmac wrong(vector<byte>(20));
    } catch (const invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
bb1d6929e95937287fa37d129b756746
0 16
sgcl::crypto::aes_cmac: a key of 20 bytes
```

## See also

- [from_key](from_key.md): a key that came with data
- [clone](clone.md): a copy, made on purpose
- [operator=](operator_assign.md): the move assignment
- [sgcl::crypto::aes_cmac](README.md)
