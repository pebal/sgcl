[sgcl](../README.md) › [net](README.md) › [dns](dns/README.md) › answer

# sgcl::net::dns::answer

```cpp
#include <sgcl/net/dns.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct dns {
        struct answer {
            dns::rcode rcode = dns::noerror;
            vector<record> answers;
            vector<record> authority;
            vector<record> additional;
            dns::security security = dns::security::unchecked;
            string security_reason;
        };
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::dns::answer` is an answer as a [name_server](dns-name_server/README.md)'s hooks see and give it, and as
[ask](dns/ask.md) gives it: its [rcode](dns-rcode.md), the records of its three sections (RFC 1035 §4.1), and what
DNSSEC validation said of it. `on_answer` reads the answer the
server made; a hook's `decision<dns::answer>::replace(a)` answers with `a` in its place. Names are absolute; one
without its final dot is taken as absolute too. The question, the flags and the OPT record are the server's: an
answer of a hook is not authoritative (no AA), offers recursion as the server does to the client, and is never kept
in the resolver's cache.

## Member objects

| Member | Description |
|---|---|
| `rcode` | the response's code; `noerror` by default, `drop` sends nothing |
| `answers` | the answer section's records ([record](dns-record/README.md)) |
| `authority` | the authority section's: an SOA of a negative answer, NS of a referral |
| `additional` | the additional section's, the OPT record left out |
| `security` | what validation said of the answer section and of a denial's proof ([security](dns-security.md)): `unchecked` unless [ask](dns/ask.md) validated it with `options::dnssec`; a hook's is not looked at |
| `security_reason` | insecure, bogus, indeterminate: why; empty otherwise |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::name_server ns;
    ns.on_query = [](const net::dns::query& q) {
        if (q.name == "app.example.test.") {
            return decision<net::dns::answer>::replace(
                {.answers = {{"app.example.test.", net::dns::type::a, 30, "192.0.2.99"}}});
        }
        return decision<net::dns::answer>::deny("unknown", net::dns::nxdomain);
    };
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    async::go(ns.async_serve(u));
    net::dns::options o = {.servers = {u.local_endpoint().to_string()}};
    println("{}", net::dns::lookup("app.example.test.", o).value()[0]);
    println("{}", net::dns::lookup("other.example.test.", o).error().message());
    ns.close();
}
```

Output:

```text
192.0.2.99
lookup other.example.test.: no such host
```

## See also

- [query](dns-query.md): the fact of the hooks
- [record](dns-record/README.md): a record of a section
- [ask, async_ask](dns/ask.md): an answer of a server
- [decision](../core/decision/README.md): what a hook returns
