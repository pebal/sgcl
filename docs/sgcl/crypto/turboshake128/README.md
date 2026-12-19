[sgcl](../../README.md) › [crypto](../README.md)

# sgcl::crypto::turboshake128

```cpp
#include <sgcl/crypto/sha3.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto {
    class turboshake128;
    class turboshake256;
}
```

`sgcl::crypto::turboshake128` is TurboSHAKE128 of [RFC 9861](https://www.rfc-editor.org/rfc/rfc9861):
[SHAKE128](../shake256/README.md) on 12 rounds of Keccak where SHA-3 has 24, about twice as fast, with a domain byte of
0x01 to 0x7F that separates its uses (0x1F, SHAKE's, by default). The 12 rounds keep a wide margin over the best
attacks known (6 rounds); it is the core of [KangarooTwelve](../kt128/README.md). `turboshake256` is the same at the rate of
SHAKE256. Go and OpenSSL have neither.

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **Not a hasher**: the output has no fixed length, so there is no `value()`. [read](read.md) gives the next `n`
  bytes and [read_to](read_to.md) fills a buffer; the first read closes the input, and every read goes on where the
  last one stopped. `update` after a read is `std::invalid_argument`. [reset](reset.md) opens the input again.
- **The output is a secret** as often as not: `read` gives a [secret_bytes](../secret_bytes/README.md).
- **A copy is a branch**, as [shake256](../shake256/README.md)'s.
- **A secret absorbed here is left behind** by an object of the program: its state is not zeroed when it dies, and after
  a read its rate holds the output's last block; [secure_zero](../secure_zero.md) over the object's bytes clears it. The
  one-shot [of](of.md) zeroes the sponge it made before it returns. The forms made for a secret:
  [kmac128](../kmac128/README.md), and [hkdf](../hkdf/README.md) over a hasher.
- **The domain is the object's**: a byte of 0x01 to 0x7F, another being `std::invalid_argument`;
  [reset](reset.md) keeps it.

## Member objects

| Constant | Value | Description |
|---|---|---|
| `block_size` | `168` (`136` for `turboshake256`) | the rate, `static constexpr size_t` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](turboshake128.md) | a sponge of a domain, its input open |
| `(destructor)` | trivial: the state is not zeroed |

#### Hashing

| Function | Description |
|---|---|
| [update](update.md) | absorbs bytes, a text through its `as_span()`, until the first read |
| [read](read.md) | the next bytes of the output, as a `secret_bytes` |
| [read_to](read_to.md) | the next bytes of the output, into a buffer |
| [reset](reset.md) | as new: the input open again, the domain kept |
| [of](of.md) | the first bytes of the output over data, in one call (static) |

## Complexity

Linear in the bytes absorbed and read, one permutation of 12 rounds a block of the rate, on the SHA-3 instructions of
ARMv8.2 where the processor has them.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 9861 §5: TurboSHAKE128 of nothing, the domain 0x1F, 32 bytes
    println(encoding::hex::encode(crypto::turboshake128::of({}, 32).as_span()));
    // two domains, two unrelated outputs
    println("{}", crypto::turboshake128::of(string("x").as_span(), 16, 0x01) ==
                      crypto::turboshake128::of(string("x").as_span(), 16, 0x02));
}
```

Output:

```text
1e415f1c5983aff2169217277d17bb538cd945a397ddec541f1ce41af2c1b74c
false
```

## See also

- [kt128](../kt128/README.md): the tree hash on it, faster still for long input
- [shake256](../shake256/README.md): SHAKE, its 24-round original
- [The module](../README.md)
