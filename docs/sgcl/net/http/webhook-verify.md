[sgcl](../../README.md) › [net](../README.md) › [http](README.md) › [webhook](webhook.md)

# sgcl::net::http::webhook::verify

```cpp
expected<void, crypto::error> verify(const http::headers& h, span<const byte> body,
                                     const verify_options& o);
```

Checks that the fields of a received webhook sign its body: any signature of `webhook-signature` by any secret (`v1`)
or Ed25519 key (`v1a`) of the options, and then `webhook-timestamp` within the tolerance of the options' instant
(`time::now()` by default), either way. A receiver whose route reads the body itself calls it; the
[verifier](webhook-verifier/README.md) middleware calls it for a route.

The signatures come first: a webhook whose signature does not verify is a `verification` error whatever its time. The
timestamp is digits only, at most 18 of them (a sign, a space or a fraction is no timestamp); the id is not empty and
holds no `.`. The id is not remembered: a webhook sent twice verifies twice.

## How it works

The secrets are read where they lie and their bytes decoded into storage zeroed as the call returns, one MAC is made
per secret over the id, the timestamp and
the body fed in turn, and each `v1` entry of the field is compared with every MAC in constant time, each comparison
whole. The field is read in place: the first 16 entries, an entry past 1 KiB skipped, a field past 16 KiB refused. A
[verifier](webhook-verifier/README.md) decodes its secrets once, where this function decodes them each call.

## Parameters

| Parameter | Description |
|---|---|
| `h` | the request's fields |
| `body` | the body as it came, read where it lies (a string's through its `as_span()`) |
| `o` | the secrets, the keys, the tolerance, the instant |

## Return value

Nothing, or the [crypto::error](../../crypto/error/README.md): `errc::verification` for a field missing or malformed or
no signature that verifies, `errc::expired` for a timestamp more than the tolerance before the instant,
`errc::not_yet_valid` for one more than the tolerance after it.

## Complexity

Linear in the body times the secrets, plus the field.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/time.h>

using namespace std::chrono_literals;
using namespace sgcl;

int main() {
    crypto::secret_text secret = net::http::webhook::make_secret();
    string body = R"({"type":"invoice.paid"})";
    auto sent = time::datetime::from_unix(1700000000);
    auto h = net::http::webhook::sign(secret, "msg_1", sent, body.as_span());
    net::http::webhook::verify_options o;
    o.secrets.push_back(secret.clone());
    for (auto delay : {0s, 300s, 301s}) {
        o.at = sent + delay;
        auto ok = net::http::webhook::verify(h, body.as_span(), o);
        println("{} s: {}", delay.count(), ok ? string("verified") : ok.error().message());
    }
    o.at = sent;
    auto other = net::http::webhook::verify(h, string("{}").as_span(), o);
    println("{}", other.error().message());
}
```

Output:

```text
0 s: verified
300 s: verified
301 s: webhook-timestamp is past the tolerance
no signature of webhook-signature verifies
```

## See also

- [verify_options](webhook-verify_options.md)
- [verifier](webhook-verifier/README.md): the middleware
- [sgcl::net::http::webhook](webhook.md)
