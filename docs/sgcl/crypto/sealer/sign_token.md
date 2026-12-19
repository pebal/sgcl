[sgcl](../../README.md) › [crypto](../README.md) › [sealer](README.md)

# sgcl::crypto::sealer::sign_token

```cpp
string sign_token(string_view payload, string_view purpose, duration valid_for) const;
```

Returns a token for a URL or a cookie whose payload anyone can read and only this set can make, valid for
`valid_for` from now: base64url without padding of `2 ‖ id (4) ‖ expiry (8, Unix milliseconds) ‖ payload ‖ HMAC
(32)`, the HMAC-SHA256 under the primary's MAC key over everything before it and the purpose. A link to reset a
password, an unsubscribe link, a state of an OAuth flow: what Rails' `MessageVerifier` and Django's `TimestampSigner`
make. "Now" is [time::now](../../time/now.md), which a manual clock moves in tests. A payload that must stay
unread goes through [seal_token](seal_token.md).

## Parameters

| Parameter | Description |
|---|---|
| `payload` | what the token carries, readable by anyone who decodes it |
| `purpose` | what the token is for; bound into the HMAC |
| `valid_for` | how long it is valid from now |

## Return value

The token, at most 64 KiB of text.

## Complexity

Linear in the size of `payload`: one HMAC.

## Exceptions

- `invalid_argument` when the token would pass 64 KiB of text: a payload of about 48 KiB or more.
- `logic_error` after [close](close.md).

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace std::chrono_literals;
using namespace sgcl;

int main() {
    auto keys = crypto::sealer::generate();
    string token = keys.sign_token("user=42", "unsubscribe", 24h);
    println("{} characters", token.size());

    // the payload is in the token, readable
    auto raw = encoding::base64::raw_url.decode(token).value();
    println("{}", string(raw.as_slice().subslice(13, 7)));
}
```

Output:

```text
70 characters
user=42
```

## See also

- [verify_token](verify_token.md): the reverse
- [seal_token](seal_token.md): the payload encrypted
- [sgcl::crypto::sealer](README.md)
