[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [webhook](../webhook.md) › [verifier](README.md)

# sgcl::net::http::webhook::verifier::wrap

```cpp
handler wrap(const handler& next) const;
```

The middleware around the handler of a receiving route: a verifier belongs to the route of one sender, whose secrets
it holds, so it is wrapped around that route rather than used for the whole server.

## Parameters

| Parameter | Description |
|---|---|
| `next` | the handler the request goes on to |

## Return value

The handler of the middleware and `next`.

## Complexity

Constant.

## Exceptions

What the copy of a function throws.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    crypto::secret_text billing = net::http::webhook::make_secret();
    crypto::secret_text shipping = net::http::webhook::make_secret();
    net::http::server srv;
    auto on_billing = [](net::http::request, net::http::response_writer w) { w.write("billing"); };
    auto on_shipping = [](net::http::request, net::http::response_writer w) { w.write("ship"); };
    net::http::webhook::verify_options billing_options;
    billing_options.secrets.push_back(billing.clone());
    net::http::webhook::verify_options shipping_options;
    shipping_options.secrets.push_back(shipping.clone());
    net::http::webhook::verifier from_billing(billing_options);
    net::http::webhook::verifier from_shipping(shipping_options);
    srv.route("POST /hooks/billing", from_billing.wrap(on_billing));
    srv.route("POST /hooks/shipping", from_shipping.wrap(on_shipping));
    string body = "{}";
    auto req = net::http::test_request("POST", "/hooks/shipping", body);
    auto fields = net::http::webhook::sign(billing, "msg_4", time::now(), body.as_span());
    for (auto [name, value] : fields) {
        req.set_header(name, value);
    }
    net::http::response_recorder rec;
    rec.serve(srv, req);
    println("{}", rec.status());
}
```

Output:

```text
401
```

## See also

- [verifier](README.md)
