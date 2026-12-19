[sgcl](../README.md) › [net](README.md) › [dns](dns/README.md) › [validator](dns-validator/README.md) › options

# sgcl::net::dns::validator::options

```cpp
#include <sgcl/net/dns.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct dns {
        class validator {
        public:
            struct options {
                vector<record> trust_anchors;
                vector<string> negative_trust_anchors;
                dns::options dns;
                fetch_function fetch;
                size_t cache_size = 4096;
            };
        };
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::dns::validator::options` is what a [validator](dns-validator/README.md) is made with: where its chains
start, the domains taken as insecure, how it fetches the keys it lacks, how many zones it keeps.

## Member objects

| Member | Description |
|---|---|
| `trust_anchors` | DS or DNSKEY records ([record](dns-record/README.md)), each the start of the chains below its owner; empty by default: the root's, KSK-2017 (20326) and KSK-2024 (38696) |
| `negative_trust_anchors` | domains taken as insecure, their subtrees with them, without a question (RFC 7646): a zone whose signatures are known broken; empty by default |
| `dns` | the servers its own fetches go to ([dns::options](dns-options.md)); by default the servers of `/etc/resolv.conf` |
| `fetch` | in place of `dns`: the program's resolver and its cache, a `fetch_function` given (name, type) and returning the response message as it came, asked with DO and CD set; empty by default |
| `cache_size` | the zones whose keys are kept at most, a CLOCK cache: past it the first zone not used since the last pass goes; 4096 by default |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::name_server ns;
    ns.put_zone(net::dns::zone::parse(R"(
$ORIGIN example.test.
$TTL 300
@      SOA    ns1 hostmaster 1 3600 600 86400 300
       NS     ns1
       DNSKEY 257 3 15 L7zfwbU4KsKHIQBjFMkRuyUuRx38esRnfVbwAttnJfk=
       RRSIG  DNSKEY 15 2 300 20600101000000 20260101000000 15738 example.test. (
              6ld4Ljh1YCklW+J4O0HHl9X3dzIn00dwMQYpV/kOzI9U+r/MJH2FCGQU
              bJwzW/kol21DU+rqoG4rJPk+/xpLBQ== )
ns1    A      127.0.0.1
www    A      192.0.2.10
       RRSIG  A 15 3 300 20600101000000 20260101000000 15738 example.test. (
              ToC3VOo+WnK7wUVk23lGPZo9y79JxBM9IVedht6C/aUUF3vLswuuwzF8
              THDirdXT6riYMQ3145CqlLlAD9UcAQ== )
_443._tcp.www TLSA 3 1 1 (
              ed422cda6171562c6556732af6ee3dab87a1c2a5cbd682b60fea872b6c672f9f )
       RRSIG  TLSA 15 5 300 20600101000000 20260101000000 15738 example.test. (
              09dfdd81QRQlMn+9zG8UTMH3KL+wWs4wyztcXKjkxglHPNoSaCxs5mkV
              m7XUQxfZang/iAYL512Tly5je7cJBQ== )
)").value());
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    async::go(ns.async_serve(u));
    net::dns::options o = {.servers = {u.local_endpoint().to_string()}};
    // the query of www.example.test. A with DO set (RFC 1035 §4.1, RFC 6891), its answer as it came
    vector<byte> query = encoding::hex::decode(
        "123401000001000000000001" "03777777076578616d706c65047465737400" "00010001"
        "0000291000000080000000").value();
    net::udp::socket s = net::udp::connect(u.local_endpoint().to_string()).value();
    s.send(query);
    vector<byte> room(4096);
    vector<byte> response(from_range, room.as_slice(0, s.receive(room).value()));
    net::dns::validator v({.negative_trust_anchors = {"example.test."}, .dns = o});
    net::dns::validator::result r = v.validate(response);
    println("{} [{}]", r.security == net::dns::security::insecure, r.reason);
    ns.close();
}
```

Output:

```text
true [a negative trust anchor at example.test.]
```

## See also

- [validator](dns-validator/README.md)
- [ds](dns-ds/README.md), [dnskey](dns-dnskey/README.md): anchors
