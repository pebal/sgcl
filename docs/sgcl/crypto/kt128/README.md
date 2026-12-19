[sgcl](../../README.md) › [crypto](../README.md)

# sgcl::crypto::kt128

```cpp
#include <sgcl/crypto/sha3.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto {
    class kt128;
    class kt256;
}
```

`sgcl::crypto::kt128` is KT128, KangarooTwelve of [RFC 9861](https://www.rfc-editor.org/rfc/rfc9861): a hash with an
output of any length on [TurboSHAKE128](../turboshake128/README.md), whose input is cut into chunks of 8192 bytes hashed
apart and joined in a tree of one level. The chunks are independent, so a long input is hashed several at a time —
here two at once, in the two halves of the processor's vector registers — and KT is several times faster than SHA-3
on files, as fast as BLAKE3 is meant to be on one core. A customization string separates its uses. `kt256` is KT256,
the same on TurboSHAKE256 with chaining values of 64 bytes, at the security of SHA3-512. Go and OpenSSL have
neither.

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **Not a hasher**: the output has no fixed length, so there is no `value()`. [read](read.md) gives the next `n`
  bytes and [read_to](read_to.md) fills a buffer; the first read closes the input, and every read goes on where the
  last one stopped. `update` after a read is `std::invalid_argument`. [reset](reset.md) opens the input again.
- **The output is a secret** as often as not: `read` gives a [secret_bytes](../secret_bytes/README.md).
- **A copy is a branch**, as [shake256](../shake256/README.md)'s.
- **A secret absorbed here is left behind** by an object of the program: its states are not zeroed when it dies,
  and after a read the final node's rate holds the output's last block; nothing public clears them (the object owns a
  copy of its customization, so its bytes are no plain struct's to zero). The one-shot [of](of.md) zeroes both
  sponges before it returns. The forms made for a secret: [kmac128](../kmac128/README.md), and
  [hkdf](../hkdf/README.md) over a hasher.
- **The customization is kept** in the object (a copy of its bytes, appended to the input when the output is
  read, as RFC 9861 has it) and [reset](reset.md) keeps it.
- **Two chunks at a time** when an update brings them whole: one call with a large buffer is faster than many small
  ones, which hash their chunks one after another. The output is the same either way.

## Member objects

| Constant | Value | Description |
|---|---|---|
| `chunk_size` | `8192` | the bytes of a chunk, a leaf of the tree, `static constexpr size_t` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](kt128.md) | a hash under a customization, its input open |
| `(destructor)` | frees the customization's copy; the state is not zeroed |

#### Hashing

| Function | Description |
|---|---|
| [update](update.md) | absorbs bytes, a text through its `as_span()`, until the first read |
| [read](read.md) | the next bytes of the output, as a `secret_bytes` |
| [read_to](read_to.md) | the next bytes of the output, into a buffer |
| [reset](reset.md) | as new: the input open again, the customization kept |
| [of](of.md) | the first bytes of the output over data, in one call (static) |

## Complexity

Linear in the bytes absorbed and read: one permutation of 12 rounds a block of the rate, two chunks' blocks through
one permutation together on arm64 with the SHA-3 instructions, a chaining value of each chunk past the first absorbed
at the end.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 9861 §5: KT128 of nothing, no customization, 32 bytes
    println(encoding::hex::encode(crypto::kt128::of({}, 32).as_span()));

    // a megabyte, in one update and in pieces of a kilobyte
    vector<byte> data(1 << 20, byte(7));
    crypto::kt128 pieces;
    for (size_t at = 0; at < data.size(); at += 1024) {
        pieces.update(span<const byte>(data.data() + at, 1024));
    }
    println("{}", pieces.read(32) == crypto::kt128::of(data, 32));
}
```

Output:

```text
1ac2d450fc3b4205d19da7bfca1b37513c0803577ac7167f06fe2ce1f0ef39e5
true
```

## See also

- [turboshake128](../turboshake128/README.md): the XOF it is built on
- [blake3](../blake3/README.md): the other fast tree hash
- [The module](../README.md)
