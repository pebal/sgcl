[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md)

# sgcl::net::s3::error

```cpp
#include <sgcl/net/s3/types.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::s3 {
    class error {
    public:
        using families = sgcl::families<sgcl::family::error>;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::s3::error` is an error of S3: the service's answer (its XML `<Error>`: the code, the message, the
resource and the request's id, with the HTTP status) or a failure of the transport (no code; the
[io::error](../../../io/error/README.md) kept). One type for the [client](../client/README.md), which reads it, and
the [server](../server/README.md), which writes it. Programs branch on [code](code.md): `NoSuchKey`,
`PreconditionFailed`, `AccessDenied`, `NoSuchBucket`. A value: copied and compared.

## Rules

- Declares [family::error](../../../core/family/error.md), the family of the library's errors: a function over any of them,
  `const req::declares<family::error> auto&`, takes it, and the text they share is the error's own
  [message](message.md).

## Member functions

| Function | Description |
|---|---|
| [(constructor)](error.md) | an empty error, the service's, or the transport's |
| [code](code.md) | the service's code; empty for the transport |
| [message](message.md) | the code, the message and the status as one text |
| [text](text.md) | the service's message alone |
| [status](status.md) | the HTTP status; 0 for the transport |
| [resource](resource.md) | the bucket or key it is of |
| [request_id](request_id.md) | the request's id |
| [transport](transport.md) | the transport's error; none for the service's |
| [operator==](operator_cmp.md) | whether two errors are the same |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    net::s3::server_options so;
    so.keys.push_back({"demo", "demo-secret", {}, true});
    net::s3::server store(net::s3::storage::memory(), so);
    net::http::test_server srv(store.handler());
    net::s3::client s3(srv.url(), {.credentials = {"demo", "demo-secret"}});
    s3.create_bucket("photos").value();
    auto o = s3.get("photos", "missing.jpg");
    println("{} {}", o.error().code(), o.error().status());
}
```

Output:

```text
NoSuchKey 404
```

## See also

- [client](../client/README.md)
- [s3](../README.md)
- [family::error](../../../core/family/error.md): the family of the library's errors, taken by `const req::declares<family::error> auto&`
