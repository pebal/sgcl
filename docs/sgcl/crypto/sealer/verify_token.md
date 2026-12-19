[sgcl](../../README.md) › [crypto](../README.md) › [sealer](README.md)

# sgcl::crypto::sealer::verify_token

```cpp
[[nodiscard]] expected<string, error> verify_token(string_view token,
                                                  string_view purpose) const;
```

Returns the payload of a token [sign_token](sign_token.md) made for `purpose` under a key of this set, when it has not
expired: the HMAC is checked in constant time first, then the expiry, so that a token of another purpose or set is
refused as such whatever its age. A token is valid through the millisecond of its expiry. Its text must be base64url
without padding as `sign_token` writes it, and at most 64 KiB long, checked before anything else; a sealed token is
not a signed one.

## Parameters

| Parameter | Description |
|---|---|
| `token` | the token's text |
| `purpose` | the purpose it was made for |

## Return value

The payload, or an [error](../error/README.md): [errc::verification](../errc.md) when the HMAC, the purpose or the key is
not this set's, [errc::expired](../errc.md) past its expiry, [errc::malformed](../errc.md) for text that is not a signed
token of this version (another alphabet, padding, longer than 64 KiB, too short), [errc::closed](../errc.md) after
[close](close.md) for a token that is one.

## Complexity

Linear in the size of `token`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace std::chrono_literals;
using namespace sgcl;

int main() {
    async::manual_clock clock;  // the time, moved by the program
    clock.install();

    auto keys = crypto::sealer::generate();
    string token = keys.sign_token("user=42", "unsubscribe", 10min);
    println("{}", keys.verify_token(token, "unsubscribe").value());
    println("{}", keys.verify_token(token, "login").error().message());

    clock.advance(11min);
    println("{}", keys.verify_token(token, "unsubscribe").error().message());
    clock.uninstall();
}
```

Output:

```text
user=42
sgcl::crypto::sealer::verify_token: the token is not this set's for this purpose
sgcl::crypto::sealer::verify_token: the token has expired
```

## See also

- [sign_token](sign_token.md): the reverse
- [open_token](open_token.md): the sealed form
- [sgcl::crypto::sealer](README.md)
