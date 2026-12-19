[sgcl](../../README.md) › [net](../README.md) › [http](README.md)

# sgcl::net::http::webhook

```cpp
#include <sgcl/net/http/webhook.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http::webhook {
    struct verify_options;
    class verifier;

    crypto::secret_text make_secret();
    http::headers sign(const crypto::secret_text& secret, const string& id, time::datetime at,
                       span<const byte> body);
    http::headers sign(const crypto::ed25519::private_key& key, const string& id, time::datetime at,
                       span<const byte> body);
    expected<void, crypto::error> verify(const http::headers& h, span<const byte> body,
                                         const verify_options& o);
    expected<http::response, io::error> send(const client& c, const string& url,
                                             const crypto::secret_text& secret,
                                             const encoding::json& payload);
    async::task<expected<http::response, io::error>> async_send(client c, string url,
                                                                crypto::secret_text secret,
                                                                encoding::json payload) noexcept;
}
```

`sgcl::net::http::webhook` is Standard Webhooks 1.0.0, the signed POSTs a service sends another when something
happens: a webhook's id, the time it was sent and its body are signed — HMAC-SHA256 under a shared secret (`v1`) or an
Ed25519 key (`v1a`) — and sent in the fields `webhook-id`, `webhook-timestamp` and `webhook-signature`, so that the
receiver knows who sent it and that it is fresh. Both sides are here: a sender's [make_secret](webhook-make_secret.md),
[sign](webhook-sign.md) and [send](webhook-send.md), a receiver's [verify](webhook-verify.md) and its middleware
[verifier](webhook-verifier/README.md). Go's standard library has none.

## Rules

- **The signed text** is `id.timestamp.body`, the timestamp the Unix seconds in decimal; `v1` is the base64 of its
  HMAC-SHA256, `v1a` the base64 of its Ed25519 signature. An id is never empty and holds no `.`: the text would read
  two ways.
- **A secret** is `whsec_` and the base64 of its bytes, as [make_secret](webhook-make_secret.md) writes one; a text
  without the prefix is taken as base64 too, and one that is not base64 as its own bytes. It is a
  [crypto::secret_text](../../crypto/secret_text/README.md): a literal converts, a secret the program holds goes to
  [sign](webhook-sign.md) and [send](webhook-send.md) by reference and into [verify_options](webhook-verify_options.md)
  by `clone()`.
- **A receiver verifies the signatures first**, then the time: a forged webhook is a `verification` error even when it
  is stale. Any signature of the field by any secret or key of the receiver verifies it, so a sender rotates its secret
  by signing with both for a while.
- **The id is not remembered**: a receiver that must process a webhook once keeps its `webhook-id`, as the spec
  advises, or runs its handler under its own [idempotency](idempotency/README.md) key.
- **Errors** are [crypto::error](../../crypto/error/README.md)s: `errc::verification` for a signature that does not
  verify or a field missing or malformed, `errc::expired` for a timestamp older than the tolerance,
  `errc::not_yet_valid` for one ahead of it.

## How it works

A `v1` MAC is made by feeding the id, the timestamp and the body to HMAC-SHA256 in turn, with no copy of the body; a
`v1a` signature is made over one copy of the signed text. A secret is read where it lies and its bytes decoded into
storage zeroed when it goes; [make_secret](webhook-make_secret.md) builds the text in such storage and hands it over
without a copy, and the task of [send](webhook-send.md) holds a `secret_text` of its own, zeroed with its frame. A
receiver decodes its secrets once (a [verifier](webhook-verifier/README.md) when it is made, which keeps their bytes,
not the secrets), makes one MAC per secret, and compares it with every `v1` entry of the field in constant time, each
comparison whole. The field is read in place: at most 16 signatures, an entry of at most 1 KiB, the field at most 16
KiB. Signing a 1 KiB body costs about 0.88 µs, as Go's crypto/hmac does, and verifying it about 0.8 µs, Go's 0.87-0.92
µs.

## Member types

| Type | Definition |
|---|---|
| [verifier](webhook-verifier/README.md) | the middleware of a receiving route: 401 for a webhook that does not verify |
| [verify_options](webhook-verify_options.md) | the secrets, the keys, the tolerance and the instant of a verification |

## Non-member functions

| Function | Description |
|---|---|
| [make_secret](webhook-make_secret.md) | a new secret, a `crypto::secret_text`: `whsec_` and the base64 of 32 random bytes |
| [send, async_send](webhook-send.md) | a payload POSTed as a signed webhook |
| [sign](webhook-sign.md) | the three fields of a webhook signed by a secret or an Ed25519 key |
| [verify](webhook-verify.md) | whether the fields sign the body, within the tolerance of the clock |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    crypto::secret_text secret = net::http::webhook::make_secret();
    net::http::webhook::verify_options o;
    o.secrets.push_back(secret.clone());
    net::http::server srv;
    auto hook = [](net::http::request, net::http::response_writer w) { w.write("accepted"); };
    srv.route("POST /hooks", net::http::webhook::verifier(o).wrap(hook));
    net::http::test_server ts(srv);
    auto event = encoding::json::parse(R"({"type": "invoice.paid", "id": 7})").value();
    auto sent = net::http::webhook::send(ts.client(), ts.url() + "/hooks", secret, event);
    println("{} {}", sent->status(), sent->text().value());
    crypto::secret_text other = net::http::webhook::make_secret();
    auto forged = net::http::webhook::send(ts.client(), ts.url() + "/hooks", other, event);
    println("{}", forged->status());
}
```

Output:

```text
200 accepted
401
```

## See also

- [idempotency](idempotency/README.md): a webhook handled once
- [sgcl::net::http](README.md)
