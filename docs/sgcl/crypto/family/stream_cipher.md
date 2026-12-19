[sgcl](../../README.md) › [crypto](../README.md) › [family](README.md)

# sgcl::crypto::family::stream_cipher

```cpp
#include <sgcl/crypto/family.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::family {
    struct stream_cipher;  // xor_key_stream(span<byte>, span<const byte>), seek(n)
}
```

The family of the stream ciphers: whatever XORs a keystream into data, each call going on where the last stopped,
moves to the start of a block of it, and declares the family in one line. Its members are
[aes_ctr](../aes_ctr/README.md), which counts blocks of 16 bytes from its IV, and [chacha20](../chacha20/README.md),
which counts blocks of 64 from its counter. It is Go's `cipher.Stream`, asked for statically. The family is static:
a function over it takes the full class and calls its operations through its own type.

## Contract

What a function over `req::declares<crypto::family::stream_cipher> auto&` may call, on an object it may change: the
keystream moves on with every call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `xor_key_stream(out, in)` | `xor_key_stream(span<byte>, span<const byte>)` | the keystream XORed into `in`, written to `out`, the input itself or apart from it | required | linear in the bytes |
| `seek(n)` | `seek(n)`, `n` an unsigned number | the keystream from the start of block `n`: a `uint64_t` for aes_ctr, a `uint32_t` counter for chacha20 | required | constant |

The contract asks for no `noexcept`.

Encryption and decryption are one call: the same `xor_key_stream` over the ciphertext from the same position gives
the text back.

## Implications

`stream_cipher` implies nothing and is implied by nothing. An [aead](aead.md) is no stream cipher: its ciphertext
carries a tag.

## Provider

None. Each cipher makes its keystream in a way of its own.

## Value

None. Nothing in the library keeps a stream cipher whose kind it does not know.

## The form of a function

- A function over any stream cipher takes the full class, `req::declares<crypto::family::stream_cipher> auto& cipher`,
  not `const`, since its position changes with every call, and calls `cipher.xor_key_stream(out, in)` and
  `cipher.seek(n)`: the class's own members run, a static call, and nothing is made at the call.
- **No authentication.** What a stream cipher gives is malleable: a bit flipped in the ciphertext flips the same bit
  of the text, and nothing tells. A message wants an [aead](aead.md) unless its protocol adds a MAC of its own; and
  two messages under one key and one IV or nonce share their keystream.
- A test checks membership with `static_assert(req::declares<T, crypto::family::stream_cipher>)`, and its negation
  for a type outside the family: an AEAD, [aes_cbc](../aes_cbc/README.md), [aes_xts](../aes_xts/README.md).

## A class of the program

A class joins by the line, `using families = sgcl::families<crypto::family::stream_cipher>;`, `xor_key_stream` and
`seek`; every function of the form above takes it then.

## Satisfied by

- [aes_ctr](../aes_ctr/README.md), [chacha20](../chacha20/README.md);
- a class with the line, `xor_key_stream` and `seek`.

Not by an AEAD, whose ciphertext carries a tag, nor by [aes_cbc](../aes_cbc/README.md) or
[aes_xts](../aes_xts/README.md), which encrypt whole blocks, nor by a class with `xor_key_stream` and no line.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any stream cipher: the bytes of a file from an offset, encrypted as the whole file would be
vector<byte> encrypt_from(req::declares<crypto::family::stream_cipher> auto& cipher, uint32_t block,
                          span<const byte> data) {
    vector<byte> out(data.size());
    cipher.seek(block);
    cipher.xor_key_stream(out, data);
    return out;
}

int main() {
    vector<byte> key =
        encoding::hex::decode("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
    vector<byte> nonce = encoding::hex::decode("000000000000004a00000000");
    crypto::chacha20 cipher(key, nonce);
    // RFC 8439 §2.4.2: its text from block 1
    string text = "Ladies and Gentlemen of the class of '99";
    println("{}", encoding::hex::encode(encrypt_from(cipher, 1, text.as_span())));
    println("{} {}", req::declares<crypto::aes_ctr, crypto::family::stream_cipher>,
            req::declares<crypto::chacha20_poly1305, crypto::family::stream_cipher>);
}
```

Output:

```text
6e2e359a2568f98041ba0728dd0d6981e97e7aec1d4360c20a27afccfd9fae0bf91b65c5524733ab
true false
```

## See also

- [The families of crypto](README.md)
- [aead](aead.md): the ciphers with a tag
- [aes_ctr](../aes_ctr/README.md), [chacha20](../chacha20/README.md): the members
- [req::declares](../../core/req/declares.md)
