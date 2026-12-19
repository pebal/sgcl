[sgcl](../../README.md) › [crypto](../README.md) › [sealer](README.md)

# sgcl::crypto::sealer::seal_token

```cpp
string seal_token(string_view payload, string_view purpose, duration valid_for) const;
```

Returns a token whose payload is encrypted, valid for `valid_for` from now: base64url without padding of `3 ‖ id (4)
‖ nonce (24) ‖` XChaCha20-Poly1305 of `expiry (8) ‖ payload` and its tag (16), the purpose in the additional data.
What a cookie holding a session's state or a link carrying an internal id needs, where [sign_token](sign_token.md)
would show the payload. "Now" is [time::now](../../time/now.md).

## Parameters

| Parameter | Description |
|---|---|
| `payload` | what the token carries, unreadable but for this set |
| `purpose` | what the token is for; bound into the seal |
| `valid_for` | how long it is valid from now |

## Return value

The token, at most 64 KiB of text.

## Complexity

Linear in the size of `payload`: one AEAD seal.

## Exceptions

- `invalid_argument` when the token would pass 64 KiB of text: a payload of about 48 KiB or more.
- `logic_error` after [close](close.md).

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace std::chrono_literals;
using namespace sgcl;

int main() {
    auto keys = crypto::sealer::generate();
    string token = keys.seal_token("cart=7,9,12", "cart", 7 * 24h);
    println("{} characters", token.size());
    println("{}", keys.open_token(token, "cart").value());
}
```

Output:

```text
86 characters
cart=7,9,12
```

## See also

- [open_token](open_token.md): the reverse
- [sign_token](sign_token.md): the payload readable
- [sgcl::crypto::sealer](README.md)
