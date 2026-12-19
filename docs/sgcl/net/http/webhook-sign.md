[sgcl](../../README.md) › [net](../README.md) › [http](README.md) › [webhook](webhook.md)

# sgcl::net::http::webhook::sign

```cpp
http::headers sign(const crypto::secret_text& secret, const string& id, time::datetime at,          // (1)
                   span<const byte> body);
http::headers sign(const crypto::ed25519::private_key& key, const string& id, time::datetime at,    // (2)
                   span<const byte> body);
```

Signs a webhook: returns its three fields, `webhook-id` (the id), `webhook-timestamp` (the Unix seconds of `at`) and
`webhook-signature`, for a request the program sends itself. The body is read during the call, where it lies: a
string's bytes through its `as_span()`, a `vector<byte>` as it is.

1. `v1,` and the base64 of the HMAC-SHA256 of `id.timestamp.body` under the secret's bytes: the base64 after `whsec_`,
   or of the whole text without that prefix, or the text's own bytes when it is not base64. The secret is read through
   `as_string_view()` and its bytes decoded into a buffer of the call, zeroed as it returns; a literal converts.
2. `v1a,` and the base64 of the Ed25519 signature of the same text, for a receiver that holds the public key.

## Parameters

| Parameter | Description |
|---|---|
| `secret` | the shared secret, a [crypto::secret_text](../../crypto/secret_text/README.md), as [make_secret](webhook-make_secret.md) writes it |
| `key` | the sender's Ed25519 key |
| `id` | the webhook's id, the same for every retry of one event; not empty, without a `.` |
| `at` | the time it is sent |
| `body` | the body, as it will be sent |

## Return value

The three fields.

## Complexity

Linear in the body.

## Exceptions

`invalid_argument` for an id that is empty or holds a `.`.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    string body = R"({"type":"invoice.paid"})";
    crypto::secret_text secret = "whsec_MfKQ9r8GKYqrTwjUPD8ILPZIo2LaLaSw";
    auto h = net::http::webhook::sign(secret, "msg_p5jXN8AQM9LWM0D4loKWxJek",
                                      time::datetime::from_unix(1674087231), body.as_span());
    for (auto [name, value] : h) {
        println("{}: {}", name, value);
    }
}
```

Output:

```text
webhook-id: msg_p5jXN8AQM9LWM0D4loKWxJek
webhook-timestamp: 1674087231
webhook-signature: v1,OqKqcVmskx9esZRw3UbRzskZjGshF/rdAFXG368CLbo=
```

## See also

- [verify](webhook-verify.md): the receiver's side
- [send, async_send](webhook-send.md): signed and sent
- [sgcl::net::http::webhook](webhook.md)
