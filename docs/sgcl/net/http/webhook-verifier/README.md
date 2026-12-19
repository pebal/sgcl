[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [webhook](../webhook.md)

# sgcl::net::http::webhook::verifier

```cpp
#include <sgcl/net/http/webhook.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http::webhook {
    class verifier;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

The [middleware](../middleware.md) of a route that receives webhooks: the body is read once, within the route's limit,
and [verified](../webhook-verify.md) with the options; a webhook that verifies goes on to the handler with its body as
it came, and one that does not is answered 401 Unauthorized with a [problem](../problem/README.md) detail that says why,
the handler not run.

## Rules

- The secrets are decoded once, when the verifier is made, into storage zeroed when the verifier's state is
  collected; the verifier keeps their bytes, the public keys, the tolerance and the instant, and no copy of the
  options' secrets.
- The body is read into memory, so the route's limit ([server](../server/README.md)'s `max_body_bytes`, or a
  [body_limit](../body_limit/README.md) outside it) bounds what a sender may post.
- The id is not remembered: a handler that must process a webhook once keeps its `webhook-id`.
- A handle of one word: copies share what it keeps of the options and are equal ([operator==](operator_cmp.md)), two
  made apart are not; it takes part in the atomics by its word ([atomic](../../../core/atomic-handle/README.md)).

## Member functions

| Function | Description |
|---|---|
| [(constructor)](webhook-verifier.md) | the middleware of the options |
| [wrap](wrap.md) | the middleware around one handler |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are the same secrets and settings |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    crypto::secret_text secret = net::http::webhook::make_secret();
    net::http::webhook::verify_options o;
    o.secrets.push_back(secret.clone());
    net::http::server srv;
    auto hook = [](net::http::request req, net::http::response_writer w) -> async::task<> {
        w.write("got " + (co_await req.async_text()).value());
    };
    srv.route("POST /hooks", net::http::webhook::verifier(o).wrap(hook));
    for (const char* key : {"right", "wrong"}) {
        string body = R"({"n":1})";
        crypto::secret_text other = net::http::webhook::make_secret();
        const crypto::secret_text& signer = *key == 'r' ? secret : other;
        auto h = net::http::webhook::sign(signer, "msg_3", time::now(), body.as_span());
        auto req = net::http::test_request("POST", "/hooks", body);
        for (auto [name, value] : h) {
            req.set_header(name, value);
        }
        net::http::response_recorder rec;
        rec.serve(srv, req);
        string answer = rec.body();
        println("{} {}", rec.status(),
                rec.status() == 200 ? answer : net::http::problem::parse(answer)->detail);
    }
}
```

Output:

```text
200 got {"n":1}
401 no signature of webhook-signature verifies
```

## See also

- [verify](../webhook-verify.md)
- [verify_options](../webhook-verify_options.md)
- [sgcl::net::http::webhook](../webhook.md)
