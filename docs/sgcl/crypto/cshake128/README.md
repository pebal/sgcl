[sgcl](../../README.md) › [crypto](../README.md)

# sgcl::crypto::cshake128

```cpp
#include <sgcl/crypto/sha3.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto {
    class cshake128;
    class cshake256;
}
```

`sgcl::crypto::cshake128` is cSHAKE128 of [SP 800-185](https://csrc.nist.gov/pubs/sp/800/185/final), Go's
`sha3.NewCSHAKE128`: [SHAKE128](../shake256/README.md) under a customization string, so that one input gives unrelated
outputs in two uses — the keys of two protocols from one secret, the hash of a domain apart from every other. A
function name, the second argument, is for the functions NIST defines on cSHAKE (KMAC, TupleHash); a program gives
the customization alone. Both empty, it is SHAKE128 itself. `cshake256` is cSHAKE256, the same on SHAKE256.

Go takes the function name first and the customization second, `NewCSHAKE128(N, S)`; here the customization, the one
a program sets, comes first and the name is left out.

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
- **The customization is kept**: [reset](reset.md) goes back to the state after it, not to SHAKE's.

## Member objects

| Constant | Value | Description |
|---|---|---|
| `block_size` | `168` (`136` for `cshake256`) | the rate, `static constexpr size_t` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](cshake128.md) | a sponge under a customization, its input open |
| `(destructor)` | trivial: the state is not zeroed |

#### Hashing

| Function | Description |
|---|---|
| [update](update.md) | absorbs bytes, a text through its `as_span()`, until the first read |
| [read](read.md) | the next bytes of the output, as a `secret_bytes` |
| [read_to](read_to.md) | the next bytes of the output, into a buffer |
| [reset](reset.md) | as new: the input open again, the customization kept |
| [of](of.md) | the first bytes of the output over data, in one call (static) |

## Complexity

Linear in the bytes absorbed and read, one permutation a block of the rate, on the SHA-3 instructions of ARMv8.2
where the processor has them; the customization costs one or two permutations more when the object is made.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // SP 800-185's cSHAKE sample #1
    vector<byte> data = encoding::hex::decode("00010203").value();
    println(encoding::hex::encode(
        crypto::cshake128::of(data, 32, string("Email Signature").as_span()).as_span()));

    // one secret, two unrelated keys
    auto encryption = crypto::cshake128::of(string("shared secret").as_span(), 16,
                                            string("encryption").as_span());
    auto signing =
        crypto::cshake128::of(string("shared secret").as_span(), 16, string("signing").as_span());
    println("{}", encryption == signing);
}
```

Output:

```text
c1c36925b6409a04f1b504fcbca9d82b4017277cb5ed2b2065fc1d3814d5aaf5
false
```

## See also

- [shake256](../shake256/README.md): SHAKE, what it is without a customization
- [kmac128](../kmac128/README.md): the MAC on cSHAKE
- [The module](../README.md)
