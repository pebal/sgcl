[sgcl](../../README.md) › [net](../README.md) › [mta_sts](README.md)

# sgcl::net::mta_sts::serve

```cpp
net::http::handler serve(const policy& p);
```

The publishing side of a policy: an [http::handler](../http/handler/README.md) that answers a GET (or a HEAD) of
`/.well-known/mta-sts.txt` with the policy's file ([to_string](policy/to_string.md)) as `text/plain`, 404 for any
other path, 405 for another method. The program routes it on its HTTPS server of the name `mta-sts.<domain>`
(a certificate of that name is what senders verify) and publishes the [record](record/README.md) with a new id
whenever the policy changes.

## Parameters

| Parameter | Description |
|---|---|
| `p` | the policy; its file is made once, as the handler is made |

## Return value

The handler.

## Complexity

Linear in the policy; each request constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::mta_sts::policy p("version: STSv1\nmode: enforce\nmx: mx.example.com\nmax_age: 604800\n");
    net::http::server srv;
    srv.route("/", net::mta_sts::serve(p));
    net::http::response_recorder rec;
    rec.serve(srv, net::http::test_request("GET", "/.well-known/mta-sts.txt"));
    println("{} {}", rec.status(), rec.header("Content-Type"));
    print("{}", rec.body().replace("\r\n", "\n"));
}
```

Output:

```text
200 text/plain
version: STSv1
mode: enforce
mx: mx.example.com
max_age: 604800
```

## See also

- [policy](policy/README.md), [record](record/README.md)
- [mta_sts](README.md)
