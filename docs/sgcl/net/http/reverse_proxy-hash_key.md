[sgcl](../../README.md) › [net](../README.md) › [http](README.md) › [reverse_proxy](reverse_proxy/README.md) › hash_key

# sgcl::net::http::reverse_proxy::hash_key

```cpp
#include <sgcl/net/http/reverse_proxy.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    class reverse_proxy {
    public:
        struct hash_key {
            enum class source : uint8_t { ip, header, cookie, query };

            hash_key::source from = source::ip;
            string name;

            static hash_key ip() noexcept;
            static hash_key header(const string& name) noexcept;
            static hash_key cookie(const string& name) noexcept;
            static hash_key query(const string& name) noexcept;

            friend bool operator==(const hash_key&, const hash_key&) noexcept = default;
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::http::reverse_proxy::hash_key` is what a [reverse_proxy](reverse_proxy/README.md) whose policy is
[consistent_hash](reverse_proxy-balancing.md) hashes a request by: the client's address, or the value of a header,
a cookie or a parameter of the URL — a user's requests then go to one backend (sticky sessions, a cache sharded by
user). A request without the key goes in turn. Behind a load balancer the client's address is the balancer's unless
the request's remote endpoint was set from `X-Forwarded-For` before the proxy.

## Member types

| Type | Definition |
|---|---|
| `source` | `ip`, `header`, `cookie`, `query`: where the key is read |

## Member objects

| Member | Description |
|---|---|
| `from` | where the key is read; `ip` by default |
| `name` | the header's, the cookie's or the parameter's name; empty for `ip` |

## Member functions

| Function | Description |
|---|---|
| `ip()` | the client's address ([request::remote_endpoint](request/remote_endpoint.md)), without its port |
| `header(name)` | a field's value (`"X-User-Id"`) |
| `cookie(name)` | a cookie's value (`"session"`) |
| `query(name)` | a parameter of the URL (`"tenant"`) |
| `operator==` | whether two keys read the same |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    auto name = [](const char* n) {
        return [n](net::http::request, net::http::response_writer w) { w.write(n); };
    };
    net::http::test_server a(name("a")), b(name("b")), c(name("c"));
    net::http::reverse_proxy::options o;
    o.policy = net::http::reverse_proxy::balancing::consistent_hash;
    o.key = net::http::reverse_proxy::hash_key::header("X-User");
    net::http::reverse_proxy proxy({a.url(), b.url(), c.url()}, o);
    for (auto user : {"alice", "bob", "carol"}) {
        string seen;
        for (int i : range(5)) {
            auto req = net::http::test_request("GET", "/");
            req.set_header("X-User", user);
            net::http::response_recorder rec;
            proxy(req, rec.writer()).wait();
            seen = seen + rec.body();
        }
        println("{} {}", user, seen == string(seen.substr(0, 1)).repeat(5));
    }
}
```

Output:

```text
alice true
bob true
carol true
```

## See also

- [reverse_proxy::balancing](reverse_proxy-balancing.md), [reverse_proxy::options](reverse_proxy-options.md)
- [hash::ring](../../hash/ring/README.md)
- [reverse_proxy](reverse_proxy/README.md)
