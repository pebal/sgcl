[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [validator](README.md)

# sgcl::net::dns::validator::validate, async_validate

```cpp
result validate(span<const byte> response) const;                                  // (1)
async::task<result> async_validate(vector<byte> response,                          // (2)
                                   async::stop_token stop = {}) const noexcept;
```

Validates a response message in wire form, as a resolver of the program's received it (asked with DO set, and CD
for a recursive server), against its own question's chain ([the rules](README.md#rules)): the verdict, the reason
of one that is not secure, the Extended DNS Error a server would answer with, and how long a secure answer may be
kept. A message that does not read is bogus.

1. Waits on the calling thread for the keys it has to fetch; with the keys cached it decides there and then.
2. The same for a task; a stop of `stop` ends the fetches, and the result is indeterminate.

## How it works

The calling thread reads the response and works its chain out from the keys the cache holds: with all of them there
it decides at once, with no task, no copy of the response and no fetch. A chain that lacks keys hands what was done
— the checks made, the budgets spent — to a task that fetches the missing DS and DNSKEY sets (through
`options::fetch`, or the servers of `options::dns`, each asked with DO and CD set) and finishes the validation; the
budgets of [the validator](README.md#how-it-works) are for the whole of it.

## Parameters

| Parameter | Description |
|---|---|
| `response` | the response message, as it came: (1) any contiguous memory, read where it lies; (2) a vector the task owns |
| `stop` | ends the validation's fetches; none by default |

## Return value

The [result](../dns-validator-result.md).

## Complexity

Linear in the response's size with the keys cached, one signature check for each RRset of the chain; a DS and a
DNSKEY question for each zone of the chain it lacks.

## Exceptions

None.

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
    // the zone's DS as the trust anchor: what its parent would publish
    net::dns::record anchor = net::dns::record::parse(
        "example.test. DS 15738 15 2 "
        "DA046EE95A50A80522EA91EC20D0B43495C2756E566DE5A7F80EC8575D7884BE").value();
    net::dns::validator v({.trust_anchors = {anchor}, .dns = o});
    o.dnssec = true;
    o.validator = v;
    // the query of www.example.test. A with DO set (RFC 1035 §4.1, RFC 6891), its answer as it came
    vector<byte> query = encoding::hex::decode(
        "123401000001000000000001" "03777777076578616d706c65047465737400" "00010001"
        "0000291000000080000000").value();
    net::udp::socket s = net::udp::connect(u.local_endpoint().to_string()).value();
    s.send(query);
    vector<byte> room(4096);
    vector<byte> response(from_range, room.as_slice(0, s.receive(room).value()));
    net::dns::validator::result r = v.validate(response);
    println("{} {}", r.security == net::dns::security::secure, r.ttl_cap);
    response[response.size() - 30] ^= byte(1);  // a bit of the signature changed on the way
    r = v.validate(response);
    println("{} [{}] {}", r.security == net::dns::security::bogus, r.reason, r.ede);
    ns.close();
}
```

Output:

```text
true 300
true [the RRSIG of www.example.test. A does not verify] 6
```

## See also

- [validator::result](../dns-validator-result.md)
- [ask, async_ask](../dns/ask.md): the module's resolver, validating
- [validator](README.md)
