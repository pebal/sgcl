[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md)

# sgcl::net::s3::object

```cpp
#include <sgcl/net/s3/client.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::s3 {
    class object
    : public net::mixin::message_body<object> {
    public:
        using families = sgcl::families<net::family::message_body>;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::s3::object` is an object as [client::get](../client/get.md) gives it: what describes it
([info](info.md)) and its body, as a stream ([body](body.md)) or whole ([bytes](bytes.md), [text](text.md)). The
body is read from the connection as it comes; once it is read to its end the connection goes back to the client's
pool, and [close](close.md) gives up a body left unread.

## Rules

- A handle of one word: a copy is the same object, and its body is read once.
- An object takes part in the atomics by its word ([atomic](../../../core/atomic-handle/README.md)),
  `atomic<net::s3::object>`, compared by identity.

## Member functions

| Function | Description |
|---|---|
| [info](info.md) | what describes the object |
| [body](body.md) | the body as a stream |
| [bytes, async_bytes](bytes.md) | the body whole, as bytes |
| [text, async_text](text.md) | the body whole, as text |
| [content_range](content_range.md) | the range's first and last byte |
| [close](close.md) | the body given up unread |
| [operator==](operator_cmp.md) | whether two handles are the same object |

#### From net::mixin::message_body

[mixin::message_body](../../mixin/message_body/README.md): the forms for a thread, each the `async_` form above waited
for; the pages above say how this message's body is read.

| Function | Description |
|---|---|
| [bytes](../../mixin/message_body/bytes.md) | the whole body as bytes, on the calling thread |
| [text](../../mixin/message_body/text.md) | the whole body as text, on the calling thread |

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
    s3.put("photos", "a.txt", "Hello, S3!").value();
    auto o = s3.get("photos", "a.txt").value();
    println("{} {}", o.info().size, o.text().value());
}
```

Output:

```text
10 Hello, S3!
```

## See also

- [family::message_body](../../family/message_body.md): the family it declares
- [client::get](../client/get.md)
- [s3](../README.md)
