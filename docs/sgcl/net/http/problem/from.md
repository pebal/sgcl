[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [problem](README.md)

# sgcl::net::http::problem::from

```cpp
static problem from(const io::error& binding_error);
```

Makes the problem that answers a binding error of [request::json](../request/json.md),
[form](../request/form.md) or [query](../request/query.md):

- 422 Unprocessable Content for a value the type refuses: a mismatched type, a missing or unknown field, a value out of
  range, invalid or unsupported, a wrong count of fields. Its `extensions` hold `"errors": [{"pointer": "#/age",
  "detail": "…"}]`, the field as a JSON Pointer in a URI fragment (RFC 9457 §3's example; the bytes a fragment may not
  hold percent-encoded), and the error's text.
- 413 Content Too Large for a body past its limit (`net::errc::body_too_large`), the error's text as `detail`.
- 400 Bad Request for anything else, a body that is not JSON or a form at all, the error's text as `detail`.

The type is `about:blank`, so the title is the status's reason phrase; `status` holds the status.

## Parameters

| Parameter | Description |
|---|---|
| `binding_error` | the error a binding returned |

## Return value

The problem.

## Complexity

Linear in the error's text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

struct signup {
    string name;
    int age = 0;

    void describe(field_list& f) {
        f.add("name", name).required();
        f.add("age", age);
    }
};

int main() {
    net::http::server srv;
    srv.route("POST /signup", [](net::http::request req,
                                 net::http::response_writer w) -> async::task<> {
        auto s = co_await req.async_json<signup>(64);
        if (!s) {
            auto p = net::http::problem::from(s.error());
            w.write(to_string(p.status) + " " + p.to_json());
        }
    });
    for (string body : {string(R"({"name": "Ann", "age": "ten"})"), string(R"({"age": 10})"),
                        string("not json"), string(100, ' ')}) {
        net::http::response_recorder rec;
        rec.serve(srv, net::http::test_request("POST", "/signup", body));
        println("{}", rec.body());
    }
}
```

Output:

```text
422 {"type":"about:blank","title":"Unprocessable Content","status":422,"errors":[{"pointer":"#/age","detail":"decode json /age: type mismatch"}]}
422 {"type":"about:blank","title":"Unprocessable Content","status":422,"errors":[{"pointer":"#/name","detail":"decode json /name: missing field"}]}
400 {"type":"about:blank","title":"Bad Request","status":400,"detail":"decode json body: syntax error"}
413 {"type":"about:blank","title":"Content Too Large","status":413,"detail":"read body 100 bytes, past 64: body too large"}
```

## See also

- [response_writer::problem](../response_writer/problem.md): (3) answers with it
- [sgcl::net::http::problem](README.md)
