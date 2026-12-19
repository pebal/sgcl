[sgcl](../../README.md) › [crypto](../README.md) › [sealer](README.md)

# sgcl::crypto::sealer::open_token

```cpp
[[nodiscard]] expected<string, error> open_token(string_view token, string_view purpose) const;
```

Returns the payload of a token [seal_token](seal_token.md) made for `purpose` under a key of this set, when it has not
expired: the token is opened first, then its expiry checked. A key id the set does not hold is refused as a wrong tag
is, after the same work. Its text must be base64url without padding and at most 64 KiB long, checked before anything
else; a signed token is not a sealed one.

## Parameters

| Parameter | Description |
|---|---|
| `token` | the token's text |
| `purpose` | the purpose it was made for |

## Return value

The payload, or an [error](../error/README.md): [errc::authentication](../errc.md) when it does not open (another set,
purpose or token), [errc::expired](../errc.md) past its expiry, [errc::malformed](../errc.md) for text that is not a
sealed token of this version, [errc::closed](../errc.md) after [close](close.md) for a token that is one.

## Complexity

Linear in the size of `token`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace std::chrono_literals;
using namespace sgcl;

int main() {
    auto keys = crypto::sealer::generate();
    string token = keys.seal_token("cart=7,9,12", "cart", 1h);
    println("{}", keys.open_token(token, "cart").value());
    println("{}", keys.open_token(token, "wishlist").error().message());
    println("{}", keys.open_token(keys.sign_token("x", "cart", 1h), "cart").error().message());
}
```

Output:

```text
cart=7,9,12
sgcl::crypto::sealer::open_token: the token does not open (another key, purpose or token)
sgcl::crypto::sealer::open_token: not a sealed token of this version
```

## See also

- [seal_token](seal_token.md): the reverse
- [verify_token](verify_token.md): the signed form
- [sgcl::crypto::sealer](README.md)
