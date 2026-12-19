[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [response_writer](README.md)

# sgcl::net::http::response_writer::problem

```cpp
void problem(int code);                            // (1)
void problem(int code, const http::problem& p);    // (2)
void problem(const io::error& binding_error);      // (3)
```

Answers with a problem detail of RFC 9457, the error body of an HTTP API: sets the status and writes the
[problem](../problem/README.md) as `application/problem+json`, or as `application/problem+xml` (the RFC's Appendix B)
when the request's `Accept` prefers `application/problem+xml` or `application/xml` to the JSON types by RFC 9110
§12.5.1. What was buffered is dropped, and so are a file written and a Content-Length the handler set.

1. The status alone: `about:blank`, its [reason](../reason.md) as the title, `Not Found` for 404.
2. The problem `p` with the status `code`, which its `status` member says in the body.
3. A binding error of [request::json](../request/json.md), [form](../request/form.md) or [query](../request/query.md)
   answered as [problem::from](../problem/from.md) makes it: 422 for a value the type refuses, with the field's JSON
   Pointer in `errors`, 413 for a body past its limit, 400 for anything else.

After the head has gone, the status and the fields stay as sent and the text is added to the body; after the response
has ended, nothing is.

## Parameters

| Parameter | Description |
|---|---|
| `code` | the status, 200 to 999 (a problem is for 4xx and 5xx) |
| `p` | the problem's members |
| `binding_error` | the error a binding returned |

## Return value

None.

## Complexity

Linear in the size of the problem and the request's `Accept` field.

## Exceptions

`invalid_argument` when `code` is not 200 to 999, before anything changes.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

struct order {
    string item;
    int count = 0;

    void describe(field_list& f) {
        f.add("item", item).required();
        f.add("count", count);
    }
};

int main() {
    net::http::server srv;
    srv.route("POST /orders", [](net::http::request req,
                                 net::http::response_writer w) -> async::task<> {
        auto o = co_await req.async_json<order>(1024);
        if (!o) {
            w.problem(o.error());
            co_return;
        }
        w.problem(403, {.type = "https://example.com/probs/out-of-credit",
                        .title = "You do not have enough credit.",
                        .detail = "Your current balance is 30, but that costs 50."});
    });
    srv.route("GET /orders/{id}", [](net::http::request, net::http::response_writer w) {
        w.problem(404);
    });

    for (const char* body : {R"({"item": "pen", "count": "two"})",
                             R"({"item": "pen", "count": 2})"}) {
        net::http::response_recorder rec;
        rec.serve(srv, net::http::test_request("POST", "/orders", body));
        println("{} {}", rec.status(), rec.header("Content-Type"));
        println("{}", rec.body());
    }
    auto req = net::http::test_request("GET", "/orders/7");
    req.set_header("Accept", "application/problem+xml");
    net::http::response_recorder rec;
    rec.serve(srv, req);
    println("{} {}", rec.status(), rec.header("Content-Type"));
    println("{}", rec.body());
}
```

Output:

```text
422 application/problem+json
{"type":"about:blank","title":"Unprocessable Content","status":422,"errors":[{"pointer":"#/count","detail":"decode json /count: type mismatch"}]}
403 application/problem+json
{"type":"https://example.com/probs/out-of-credit","title":"You do not have enough credit.","status":403,"detail":"Your current balance is 30, but that costs 50."}
404 application/problem+xml
<?xml version="1.0" encoding="UTF-8"?>
<problem xmlns="urn:ietf:rfc:7807"><type>about:blank</type><title>Not Found</title><status>404</status></problem>
```

## See also

- [problem](../problem/README.md): the members, the JSON and XML forms
- [error](error.md): a line of plain text
- [sgcl::net::http::response_writer](README.md)
