[sgcl](../../README.md) › [crypto](../README.md) › [aes_xts](README.md)

# sgcl::crypto::aes_xts::encrypt_to

```cpp
void encrypt_to(span<byte> out, span<const byte> unit, uint64_t sector) const;    // (1)
void encrypt_to(span<byte> out, span<const byte> unit,                            // (2)
                const array<byte, 16>& tweak) const;
```

1. Encrypts the data unit `unit` under its number `sector`, the tweak the number little-endian in 16 bytes, into
   `out`, which may be `unit` itself: a sector encrypted in place.
2. The same under a tweak of 16 bytes given as they are, for a format whose tweak is not a sector's number.

A last block that is not whole takes the end of the one before (ciphertext stealing, IEEE 1619 §5.3.2); nothing is
added and nothing allocated.

## Parameters

| Parameter | Description |
|---|---|
| `out` | where the unit goes: at least `unit.size()` bytes, `unit` itself or not overlapping it |
| `unit` | the data unit, 16 bytes up to `max_unit_size` |
| `sector` | the unit's number |
| `tweak` | the 16 bytes of the tweak |

## Return value

None.

## Complexity

Linear in `unit.size()`.

## Exceptions

- `invalid_argument` when `unit` holds fewer than 16 bytes, or `out` overlaps it other than exactly.
- `length_error` when `unit` holds more than `max_unit_size` bytes, or `out` fewer than `unit`.
- `logic_error` when the object was moved from and holds no key.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::aes_xts xts(crypto::random::bytes(64));
    vector<byte> sector(4096, byte(7));
    xts.encrypt_to(sector, sector, 12);  // in place
    xts.decrypt_to(sector, sector, 12);
    println("{}", sector == vector<byte>(4096, byte(7)));

    // the sector's number is the tweak little-endian
    array<byte, 16> tweak{};
    tweak[0] = byte(12);
    vector<byte> a(100), b(100);
    xts.encrypt_to(a, vector<byte>(100), 12);
    xts.encrypt_to(b, vector<byte>(100), tweak);
    println("{}", a == b);
}
```

Output:

```text
true
true
```

## See also

- [encrypt](encrypt.md): into a new vector
- [decrypt_to](decrypt_to.md): the other way
- [sgcl::crypto::aes_xts](README.md)
