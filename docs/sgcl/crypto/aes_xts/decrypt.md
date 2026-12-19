[sgcl](../../README.md) › [crypto](../README.md) › [aes_xts](README.md)

# sgcl::crypto::aes_xts::decrypt

```cpp
vector<byte> decrypt(span<const byte> unit, uint64_t sector) const;
```

Decrypts the data unit `unit` under its number `sector` into a new vector of the same length: the tweak is the number
little-endian in 16 bytes, as dm-crypt's `plain64` and Go's `xts` have it. A last block that is not whole takes the
end of the one before (ciphertext stealing, IEEE 1619 §5.3.2).

## Parameters

| Parameter | Description |
|---|---|
| `unit` | the data unit, 16 bytes up to `max_unit_size` |
| `sector` | the unit's number |

## Return value

The unit decrypted, `unit.size()` bytes.

## Complexity

Linear in `unit.size()`.

## Exceptions

- `invalid_argument` when `unit` holds fewer than 16 bytes.
- `length_error` when `unit` holds more than `max_unit_size` bytes.
- `logic_error` when the object was moved from and holds no key.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::aes_xts xts(crypto::random::bytes(32));
    string text = "a unit of 20 bytes..";
    vector<byte> sealed = xts.encrypt(text.as_span(), 42);
    vector<byte> back = xts.decrypt(sealed, 42);
    println("{} {}", sealed.size(), string(reinterpret_cast<const char*>(back.data()), back.size()));
    println("{}", xts.decrypt(sealed, 43) == back);  // another sector's number
}
```

Output:

```text
20 a unit of 20 bytes..
false
```

## See also

- [encrypt](encrypt.md): the other way
- [decrypt_to](decrypt_to.md): into the caller's buffer
- [sgcl::crypto::aes_xts](README.md)
