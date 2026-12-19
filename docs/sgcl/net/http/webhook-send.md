[sgcl](../../README.md) › [net](../README.md) › [http](README.md) › [webhook](webhook.md)

# sgcl::net::http::webhook::send, async_send

```cpp
expected<http::response, io::error> send(const client& c, const string& url,                     // (1)
                                         const crypto::secret_text& secret,
                                         const encoding::json& payload);
async::task<expected<http::response, io::error>> async_send(client c, string url,                // (2)
                                                            crypto::secret_text secret,
                                                            encoding::json payload) noexcept;
```

Sends a webhook: the payload's compact JSON POSTed to `url` through the client, with `Content-Type: application/json`,
a fresh id (`msg_` and a UUID version 7), the time now and its `v1` signature under the secret.

1. Blocks the thread until the response's head has come: for a thread of the program, never for a worker. The secret
   is taken by reference; the exchange works on a copy of its own.
2. The same as a task: `co_await net::http::webhook::async_send(...)`. The secret is taken by value — a temporary,
   `std::move(s)` or `s.clone()`, since a `crypto::secret_text` lvalue does not pass by value — and the task's frame
   holds it, zeroed when the frame goes.

- (1–2) The response is returned whatever its status: a 2xx is a delivery, the spec says, and anything else the
  program retries as it decides, with [sign](webhook-sign.md) and its own request when it keeps the id of the first try.

## Parameters

| Parameter | Description |
|---|---|
| `c` | the client it goes through |
| `url` | the receiver's endpoint |
| `secret` | the shared secret, a [crypto::secret_text](../../crypto/secret_text/README.md) |
| `payload` | the event as JSON |

## Return value

The response, or the [io::error](../../io/error/README.md) of the exchange.

## Complexity

Linear in the payload.

## Exceptions

None.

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
    auto hook = [o](net::http::request req, net::http::response_writer w) -> async::task<> {
        string body = (co_await req.async_text()).value();
        auto ok = net::http::webhook::verify(req.headers(), body.as_span(), o);
        string id = req.header("webhook-id").substr(0, 4);
        w.write(string(ok ? "verified " : "refused ") + id + " " + body);
    };
    srv.route("POST /hooks", hook);
    net::http::test_server ts(srv);
    auto event = encoding::json::parse(R"({"type": "invoice.paid"})").value();
    auto res = net::http::webhook::send(ts.client(), ts.url() + "/hooks", secret, event);
    println("{}", res->text().value());
}
```

Output:

```text
verified msg_ {"type":"invoice.paid"}
```

## See also

- [sign](webhook-sign.md)
- [sgcl::net::http::webhook](webhook.md)
