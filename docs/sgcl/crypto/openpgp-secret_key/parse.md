[sgcl](../../README.md) › [crypto](../README.md) › [openpgp](../openpgp.md) › [secret_key](README.md)

# sgcl::crypto::openpgp::secret_key::parse

```cpp
static expected<secret_key, error> parse(span<const byte> data, span<const byte> passphrase = {},
                                         const limits& l = {});
```

Reads a secret key, armored (`PRIVATE KEY BLOCK`) or binary, its certificate checked as
[certificate::parse](../openpgp-certificate/parse.md) checks one, and opens its protected secrets with `passphrase`: v6
keys under Argon2 and AEAD (S2K usage 253), v4 keys under CFB and SHA-1 (usage 254) or AEAD; a key in the clear needs
none. Every secret is checked against its public key. GnuPG's stubs (a secret kept on a card) are read as keys without
their secrets. The cost of the passphrase's derivations is bounded by `l` before it is spent: a key that asks more
is refused, not derived.

## How it works

Each S2K is derived once per distinct specifier and key size in the call, kept in a tree and found again in O(log n), so
the components of a key that share one pay for it once; all of the call's Argon2 derivations together stay within
`l.max_argon2_total` and its iterated ones within `l.max_s2k_hashing`. The secrets go from the data into the key's
[secret_bytes](../secret_bytes/README.md), a part of up to 64 bytes inline in the key's state, a longer one in plain
memory of its own.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the secret key, armored or binary |
| `passphrase` | the passphrase of a protected key; empty by default |
| `l` | the [limits](../openpgp-limits.md) of the derivations; by default 256 MiB and 10 passes of Argon2 an S2K, 1 GiB of bytes × passes a call |

## Return value

The key, or an [error](../error/README.md): [errc::authentication](../errc.md) for a wrong passphrase (or none for a
protected key), [errc::unsupported](../errc.md) for a derivation beyond `l` (the message naming the limit) and a key
outside the profile,
[errc::malformed](../errc.md) for data that is not one secret key (with the offset; data after it too).

## Complexity

Linear in the size of `data`, one signature check per binding, and the S2K derivations of its distinct specifiers.

## Exceptions

None.

## Notes

RFC 9580's first recommended Argon2 set (one pass, 4 lanes, 2 GiB), which its own example key A.5 uses, is above the
default limits: such a key is opened with
`limits{.max_argon2_memory = uint64_t(2) << 30, .max_argon2_total = uint64_t(2) << 30}` given, by a program that
accepts that memory. A key this module protects ([to_armor](to_armor.md): one specifier of 64 MiB and three passes for
all its key packets) reads under the defaults whatever its count of subkeys. A key the module protected before it
shared one specifier among its packets has a specifier a packet: it reads under the defaults up to five key packets,
and more need `limits::max_argon2_total` raised, by 192 MiB of memory × passes a packet.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

// RFC 9580 A.4: the secret key of A.3's certificate, unprotected
const char a4[] = R"(-----BEGIN PGP PRIVATE KEY BLOCK-----

xUsGY4d/4xsAAAAg+U2nu0jWCmHlZ3BqZYfQMxmZu52JGggkLq2EVD34laMAGXKB
exK+cH6NX1hs5hNhIB00TrJmosgv3mg1ditlsLfCsQYfGwoAAABCBYJjh3/jAwsJ
BwUVCg4IDAIWAAKbAwIeCSIhBssYbE8GCaaX5NUt+mxyKwwfHifBilZwj2Ul7Ce6
2azJBScJAgcCAAAAAK0oIBA+LX0ifsDm185Ecds2v8lwgyU2kCcUmKfvBXbAf6rh
RYWzuQOwEn7E/aLwIwRaLsdry0+VcallHhSu4RN6HWaEQsiPlR4zxP/TP7mhfVEe
7XWPxtnMUMtf15OyA51YBMdLBmOHf+MZAAAAIIaTJINn+eUBXbki+PSAld2nhJh/
LVmFsS+60WyvXkQ1AE1gCk95TUR3XFeibg/u/tVY6a//1q0NWC1X+yui3O24wpsG
GBsKAAAALAWCY4d/4wKbDCIhBssYbE8GCaaX5NUt+mxyKwwfHifBilZwj2Ul7Ce6
2azJAAAAAAQBIKbpGG2dWTX8j+VjFM21J0hqWlEg+bdiojWnKfA5AQpWUWtnNwDE
M0g12vYxoWM8Y81W+bHBw805I8kWVkXU6vFOi+HWvv/ira7ofJu16NnoUkhclkUr
k0mXubZvyl4GBg==
-----END PGP PRIVATE KEY BLOCK-----
)";

int main() {
    auto key = crypto::openpgp::secret_key::parse(crypto::secret_text(a4).as_span());
    println("{}", key->public_certificate().fingerprint());
}
```

Output:

```text
CB186C4F0609A697E4D52DFA6C722B0C1F1E27C18A56708F6525EC27BAD9ACC9
```

## See also

- [to_armor](to_armor.md): the reverse
- [limits](../openpgp-limits.md): the costs a key may ask
- [sgcl::crypto::openpgp::secret_key](README.md)
