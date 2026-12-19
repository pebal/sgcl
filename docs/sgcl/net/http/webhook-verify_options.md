[sgcl](../../README.md) › [net](../README.md) › [http](README.md) › [webhook](webhook.md)

# sgcl::net::http::webhook::verify_options

```cpp
#include <sgcl/net/http/webhook.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http::webhook {
    struct verify_options {
        vector<crypto::secret_text> secrets;
        vector<crypto::ed25519::public_key> keys;
        duration tolerance = std::chrono::minutes(5);
        optional<time::datetime> at;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::http::webhook::verify_options` is what a receiver of webhooks trusts, for [verify](webhook-verify.md) and a
[verifier](webhook-verifier/README.md): the sender's secrets and keys and how far a webhook's time may be from the
clock. A plain struct, its fields set by name.

## Member objects

| Member | Description |
|---|---|
| `secrets` | the sender's shared secrets (`v1`), more than one while it rotates them, each a [crypto::secret_text](../../crypto/secret_text/README.md): a literal goes in a designated initializer (`{.secrets = {"whsec_…"}}`), a secret the program holds by `o.secrets.push_back(s.clone())`, since an lvalue in a braced list would be a copy by passing, which the type refuses; a copy of the struct copies them into storage of its own, each zeroed when its copy goes |
| `keys` | the sender's Ed25519 public keys (`v1a`) |
| `tolerance` | how far `webhook-timestamp` may be from the instant, before or after it, in whole seconds; 5 minutes by default, the spec's |
| `at` | the instant checked against; `nullopt`, the default: `time::now()` when the webhook is verified (a test's manual clock too) |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/time.h>

using namespace std::chrono_literals;
using namespace sgcl;

int main() {
    crypto::secret_text old_secret = net::http::webhook::make_secret();
    crypto::secret_text new_secret = net::http::webhook::make_secret();
    auto at = time::datetime::from_unix(1700000000);
    string body = "{}";
    auto h = net::http::webhook::sign(old_secret, "msg_2", at, body.as_span());
    net::http::webhook::verify_options o{.tolerance = 60s, .at = at + 30s};
    o.secrets.push_back(new_secret.clone());
    o.secrets.push_back(old_secret.clone());
    println("{}", net::http::webhook::verify(h, body.as_span(), o).has_value());
}
```

Output:

```text
true
```

## See also

- [verify](webhook-verify.md)
- [sgcl::net::http::webhook](webhook.md)
