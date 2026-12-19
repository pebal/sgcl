[sgcl](../README.md) › [net](README.md) › [dns](dns/README.md) › query

# sgcl::net::dns::query

```cpp
#include <sgcl/net/dns_server.h>

namespace sgcl::net {
    struct dns {
        struct query {
            string name;
            dns::type type = dns::type::a;
            ip_address client;
            optional<ip_network> client_subnet;
            dns::transport transport = dns::transport::udp;
            bool recursion_desired = false;
            bool dnssec_ok = false;
            string server_name;
            string path;
        };
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::dns::query` is a query as a [name_server](dns-name_server/README.md)'s hooks see it, `on_query`'s and
`on_answer`'s argument: the question, who asked and how. Made only when a hook is set; the hook reads it, it never
changes the client (a fact of identity is never mapped, DESIGN 534). The name comes lowercased, so that a hook
compares it as it is, whatever case a resolver randomized the question into (the response echoes the client's
case).

## Member objects

| Member | Description |
|---|---|
| `name` | the question's name, absolute, lowercased: `"app.example.com."` |
| `type` | the question's [type](dns-type.md) |
| `client` | the peer's address; with the server's `use_client_subnet`, the address of the query's EDNS Client Subnet when it has one |
| `client_subnet` | the EDNS Client Subnet the query carried (RFC 7871), as sent; none without one |
| `transport` | how the query came: UDP, TCP, TLS, HTTPS ([transport](dns-transport.md)) |
| `recursion_desired` | the query's RD bit |
| `dnssec_ok` | the query's DO bit (RFC 3225) |
| `server_name` | over TLS the client's SNI, over HTTPS the request's host; empty otherwise |
| `path` | over HTTPS the request's path, `"/dns-query/kids"`; empty otherwise |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::name_server ns;
    ns.put_zone(net::dns::zone("example.test.", {{.name = "www", .type = net::dns::type::a, .data = "192.0.2.1"}}));
    ns.on_query = [](const net::dns::query& q) {
        println("{} {} {} {}", q.name, to_string(q.type), q.client, to_string(q.transport));
        return decision<net::dns::answer>::allow();
    };
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    async::go(ns.async_serve(u));
    net::dns::lookup_txt("WWW.Example.Test.", {.servers = {u.local_endpoint().to_string()}});
    ns.close();
}
```

Output:

```text
www.example.test. TXT 127.0.0.1 udp
```

## See also

- [answer](dns-answer.md): the subject of the hooks
- [name_server](dns-name_server/README.md): `on_query`, `on_answer`
- [decision](../core/decision/README.md): what a hook returns
