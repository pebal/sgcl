[sgcl](../../../README.md) › [net](../../README.md) › [sasl](../README.md) › [scram_credentials](README.md)

# sgcl::net::sasl::scram_credentials::derive

```cpp
static scram_credentials derive(string_view password, scram_hash h = scram_hash::sha256,    // (1)
                                uint32_t iterations = 4096);
static scram_credentials derive(string_view password, scram_hash h,                         // (2)
                                const vector<byte>& salt, uint32_t iterations);
```

What a server keeps of a password (RFC 5802 §3): SaltedPassword = PBKDF2(SASLprep(password), salt, iterations),
StoredKey = H(HMAC(SaltedPassword, "Client Key")), ServerKey = HMAC(SaltedPassword, "Server Key").

1. A new random salt of 16 bytes.
2. The salt given (to check stored values, a test's vector).

The password is read where it is given, as a view: a literal, a `string`, a
[crypto::secret_text](../../../crypto/secret_text/README.md)'s `as_string_view()`. Its SASLprep'd form and the
SaltedPassword lie in storage of the call that zeroes itself when the call returns, and the keys are written straight
into the credentials' [secret_bytes](../../../crypto/secret_bytes/README.md); a password past ASCII passes on its way
through the buffers of the normalization (NFKC), which are not zeroed.

## Parameters

| Parameter | Description |
|---|---|
| `password` | the password |
| `h` | SHA-1 or SHA-256 |
| `salt` | the salt |
| `iterations` | PBKDF2's, 4096 by default (RFC 7677's least) |

## Return value

The credentials.

## Complexity

The PBKDF2 of the iterations.

## Exceptions

`invalid_argument` for a password SASLprep refuses, or no iteration.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/sasl.h>

using namespace sgcl;

int main() {
    auto salt = encoding::base64::standard.decode("W22ZaJ0SNY7soEsUEjb6gQ==");
    auto c = net::sasl::scram_credentials::derive("pencil", net::sasl::scram_hash::sha256,
                                                  *salt, 4096);
    println("{}", encoding::base64::standard.encode(c.stored_key));
}
```

Output:

```text
WG5d8oPm3OtcPnkdi4Uo7BkeZkBFzpcXkuLmtbsT4qY=
```

## See also

- [to_string](to_string.md)
- [scram_credentials](README.md)
