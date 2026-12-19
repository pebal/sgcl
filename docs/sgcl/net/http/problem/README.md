[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md)

# sgcl::net::http::problem

```cpp
#include <sgcl/net/http/problem.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    struct problem {
        string type = "about:blank";
        string title;
        string detail;
        string instance;
        encoding::json extensions;
        int status = 0;

        static problem from(const io::error& binding_error);
        static expected<problem, encoding::error> parse(string_view text) noexcept;
        string to_json(int status = 0) const;
        string to_xml(int status = 0) const;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::http::problem` is a problem detail of RFC 9457, the body an HTTP API answers an error with: a URI of the
problem's type, a short title, a text for this occurrence, a URI of the occurrence, and members of the API's own. A
handler answers with one through [response_writer::problem](../response_writer/problem.md), which writes it as
`application/problem+json` or, for a client that prefers it, `application/problem+xml`; a client reads one back with
[parse](parse.md). A plain struct, its fields set by name. Go's standard library has none.

## Rules

- A member left empty is not written, but for `type`, which is `about:blank` when empty, and for the title of
  `about:blank`, which is the status's [reason](../reason.md) (RFC 9457 §4.2.1).
- `status` is the status the body states; [to_json](to_json.md) and [to_xml](to_xml.md) take another, and a
  [response_writer::problem](../response_writer/problem.md) writes the response's.
- `extensions` are the members of an object, written after the standard ones; an extension named as a standard member
  is left out, and a value that is not an object adds none.

## Member objects

| Member | Description |
|---|---|
| `type` | a URI reference of the problem's type, its documentation; `about:blank` by default: the status says it all |
| `title` | a short summary of the type, the same for every occurrence; for `about:blank`, the reason phrase when empty |
| `detail` | a text for this occurrence, for the client to read, not to parse |
| `instance` | a URI reference of this occurrence |
| `extensions` | further members as a JSON object: `"errors"`, `"balance"` |
| `status` | the status the body states; 0: none, or the one the writer gives |

## Member functions

| Function | Description |
|---|---|
| [from](from.md) | the problem of a binding error: 422, 400 or 413 and the field's JSON Pointer |
| [parse](parse.md) | a problem read from its JSON text |
| [to_json](to_json.md) | the text of `application/problem+json` |
| [to_xml](to_xml.md) | the text of `application/problem+xml` |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::problem p{.type = "https://example.com/probs/out-of-credit",
                         .title = "You do not have enough credit.",
                         .detail = "Your current balance is 30, but that costs 50.",
                         .instance = "/account/12345/msgs/abc",
                         .extensions = encoding::json::parse(R"({"balance": 30})").value()};
    println("{}", p.to_json(403));
    println("{}", net::http::problem().to_json(404));
}
```

Output:

```text
{"type":"https://example.com/probs/out-of-credit","title":"You do not have enough credit.","status":403,"detail":"Your current balance is 30, but that costs 50.","instance":"/account/12345/msgs/abc","balance":30}
{"type":"about:blank","title":"Not Found","status":404}
```

## See also

- [response_writer::problem](../response_writer/problem.md): a problem as the response
- [sgcl::net::http](../README.md)
