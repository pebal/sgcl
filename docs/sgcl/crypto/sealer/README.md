[sgcl](../../README.md) › [crypto](../README.md)

# sgcl::crypto::sealer

```cpp
#include <sgcl/crypto/sealer.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto {
    class sealer;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::sealer` is a set of keys for a program's own data: one primary key that seals, and earlier keys that
still open what they sealed, each with an id the sealed data carries, so that a key can be rotated without breaking
anything it sealed. It is what Google Tink's keysets, Rails' `MessageEncryptor` and `MessageVerifier` and Django's
signing give: data sealed for the program itself ([seal](seal.md), [open](open.md)), tokens for URLs and cookies,
signed with the payload readable ([sign_token](sign_token.md)) or sealed ([seal_token](seal_token.md)), each with a
purpose and an expiry, and envelope encryption of data of any size ([seal_stream](seal_stream.md)): a fresh data key
per object, wrapped by the primary, so that [rewrap](rewrap.md) moves an object to a new primary by its header
alone. Go has none of these in its standard library.

The set is immutable: [rotate](rotate.md) and [retire](retire.md) give a new one. It is kept between runs sealed
under a wrapping key ([export_keys](export_keys.md), [import_keys](import_keys.md)) or in the system's keyring
([from_keyring](from_keyring.md), [to_keyring](to_keyring.md)).

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **A purpose binds.** Every call takes a purpose, bound into what is sealed or signed: a cookie sealed for
  `"session"` does not open as a `"reset-link"`, and a token of one form is not taken as the other.
- **One key, one use.** Each use takes its own key, derived by HKDF-SHA256 from the set's key (`"sgcl sealer v1
  aead"`, `"… mac"`, `"… wrap"`), so one key never serves two algorithms. A key's id is the first 4 bytes of
  HMAC-SHA256(key, `"id"`).
- **No oracle of the keys.** Sealed data whose key id the set does not hold fails as a wrong tag does, after the same
  work: the answer does not tell which keys exist.
- **Errors are crypto's**: [errc::authentication](../errc.md) for sealed data, a sealed token or a stream that does
  not open, [errc::verification](../errc.md) for a signed token whose HMAC or purpose is wrong,
  [errc::expired](../errc.md) past a token's expiry (checked after its authenticity), [errc::malformed](../errc.md)
  for data of another version or too short to be one. A broken contract of the program — a payload too large for a
  token, retiring the primary — throws.
- **The keys never lie in managed memory.** They are in plain memory held through the set's state; a copy of the set
  is a handle of one word that shares them, and `==` compares handles.
- **[close](close.md) ends the set's work.** It zeroes and frees the keys at once, or, when a use runs on another
  thread, that use does it as it ends; it never waits. It closes the set for every copy, and a second call does
  nothing. After it an operation with an [expected](../../core/expected/README.md) answers
  [errc::closed](../errc.md) ([open](open.md), [open_secret](open_secret.md), [verify_token](verify_token.md),
  [open_token](open_token.md), [rewrap](rewrap.md), [to_keyring](to_keyring.md)), the stream forms
  `io::errc::closed` ([seal_stream](seal_stream.md), [open_stream](open_stream.md)), and the others throw
  `std::logic_error` ([rotate](rotate.md), [retire](retire.md), [keys](keys.md), [seal](seal.md),
  [sign_token](sign_token.md), [seal_token](seal_token.md), [export_keys](export_keys.md)). Without `close()` the
  keys are zeroed when the collector takes the state after its last copy goes, which may be long after their last
  use.

## How it works

The formats, every integer big-endian:

- sealed data: `1 ‖ id (4) ‖ nonce (24) ‖ ciphertext ‖ tag (16)`, XChaCha20-Poly1305 with a random nonce of 192 bits
  (no nonce state, safe for any number of messages per key), the additional data `"sgcl-sealer-1" ‖ purpose`: 45 bytes
  over the data;
- a signed token: base64url without padding of `2 ‖ id (4) ‖ expiry (8, Unix milliseconds) ‖ payload ‖ HMAC (32)`,
  the HMAC-SHA256 over everything before it, the purpose's length (4) and its bytes;
- a sealed token: base64url of `3 ‖ id (4) ‖ nonce (24) ‖` XChaCha20-Poly1305 of `expiry (8) ‖ payload` and its tag
  (16), the additional data `"sgcl-sealer-3" ‖ purpose`;
- a stream: `4 ‖ id (4) ‖ nonce (24) ‖` the data key sealed under the wrap key (32 + 16), 77 bytes
  (`stream_header_size`), then the data in chunks of 65536 bytes, the last one shorter (empty only for empty data),
  each ChaCha20-Poly1305 under the data key with the nonce `counter (11) ‖ last (1)` and the additional data
  `"sgcl-sealer-4" ‖ purpose`, age's STREAM.

A key is found by its id with a scan of at most 1024 ids. A seal or an open is one AEAD call over the data and one
allocation of the result; a token one HMAC or one AEAD call; a stream holds two chunks of buffer, 2 × (64 KiB + 16)
bytes, whatever its size, and [rewrap](rewrap.md) touches the header alone.

What keeps [close](close.md) apart from the uses of the keys costs the set 2176 bytes of its state on arm64 (1088 on
x86-64, computed, not yet measured), whatever the number of keys: an end mark and 16 counters, each on a cache line of
its own, a thread given one at its first use, so two threads share one only when 15 others came between them. A use
allocates nothing and takes no lock: two atomic operations on its thread's counter and a read of the end mark.
`close()` takes no lock and waits for no use: one atomic store and a look at the 16 counters, the last use to end
zeroing the keys. A stream holds the set only while its data key is wrapped or unwrapped: the rest of the stream runs
on its own data key.

## Member types

| Type | Definition |
|---|---|
| [key_info](../sealer-key_info.md) | a key of the set as [keys](keys.md) lists it: its id, when it was made, whether it is the primary |

## Member objects

| Constant | Value | Description |
|---|---|---|
| `stream_header_size` | `77` | the bytes of a stream's header, what [rewrap](rewrap.md) reads and writes, `static constexpr size_t` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](sealer.md) | a copy, sharing the keys; a set is made by the static functions |
| [generate](generate.md) | a set of one new random key (static) |
| [from_key](from_key.md) | a set of one key of 32 bytes (static) |
| [from_keys](from_keys.md) | a set of a primary key and earlier ones (static) |

#### Keys

| Function | Description |
|---|---|
| [rotate](rotate.md) | a new set with a new random primary, this set's keys kept to open |
| [retire](retire.md) | a new set without a key |
| [keys](keys.md) | the keys, the primary first |

#### Sealed data

| Function | Description |
|---|---|
| [seal](seal.md) | data sealed under the primary for a purpose |
| [open](open.md) | the data of what was sealed for a purpose |
| [open_secret](open_secret.md) | the same into a `secret_bytes` |

#### Tokens

| Function | Description |
|---|---|
| [sign_token](sign_token.md) | a token whose payload anyone can read and only this set can make |
| [verify_token](verify_token.md) | the payload of a signed token |
| [seal_token](seal_token.md) | a token whose payload is encrypted |
| [open_token](open_token.md) | the payload of a sealed token |

#### Streams

| Function | Description |
|---|---|
| [seal_stream](seal_stream.md) | a stream sealed under a fresh data key, one chunk of memory |
| [open_stream](open_stream.md) | a sealed stream opened chunk by chunk |
| [rewrap](rewrap.md) | a stream's header with its data key wrapped under the primary |

#### Keeping the set

| Function | Description |
|---|---|
| [export_keys](export_keys.md) | the keys sealed under a wrapping key, as JSON text |
| [import_keys](import_keys.md) | the set of that text (static) |
| [from_keyring](from_keyring.md) | the set kept in the system's keyring, made when there is none (static) |
| [to_keyring](to_keyring.md) | the set stored in the system's keyring |

#### Closing

| Function | Description |
|---|---|
| [close](close.md) | the end of the set's work: its keys zeroed, for every copy |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two handles are the same set |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace std::chrono_literals;
using namespace sgcl;

int main() {
    auto keys = crypto::sealer::generate();

    // a cookie's value, sealed for one purpose
    auto cookie = keys.seal(string("user=42").as_span(), "session");
    println("{}", string(keys.open(cookie, "session").value()));
    println("{}", keys.open(cookie, "reset-link").error().message());

    // after a rotation the old key still opens, the new one seals
    auto next = keys.rotate();
    println("{} keys, {}", next.keys().size(), next.open(cookie, "session").has_value());

    // a link that carries its payload and expires in an hour
    string token = next.sign_token("reset:42", "reset-link", 1h);
    println("{}", next.verify_token(token, "reset-link").value());
}
```

Output:

```text
user=42
sgcl::crypto::sealer::open: the data does not open (another key, purpose or data)
2 keys, true
reset:42
```

## See also

- [xchacha20_poly1305](../xchacha20_poly1305/README.md), [chacha20_poly1305](../chacha20_poly1305/README.md),
  [hmac](../hmac/README.md), [hkdf](../hkdf/README.md): what it is built of
- [age](../age.md): files encrypted to someone else's key
- [keyring](../keyring.md): where a set may be kept
- [The module](../README.md)
