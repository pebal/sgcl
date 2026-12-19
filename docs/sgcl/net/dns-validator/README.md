[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › validator

# sgcl::net::dns::validator

```cpp
#include <sgcl/net/dns.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct dns {
        class validator {
        public:
            using fetch_function = function<async::task<expected<vector<byte>, io::error>>(
                const string& name, dns::type type)>;
            struct options;
            struct result;
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::dns::validator` is a DNSSEC validator (RFC 4033, 4034, 4035, NSEC3 of RFC 5155, RFC 6840, RFC 9276): the
trust anchors, the DNSKEY and DS sets validated so far, and how it fetches the sets it lacks. It says of a response
whether a chain of signatures leads from an anchor to its records, or to the proof that there are none
([security](../dns-security.md)). The module's resolver validates through it with
[options](../dns-options.md)`::dnssec` — [ask](../dns/ask.md), [lookup_tlsa](../dns/lookup_tlsa.md), every lookup —
as does a [name_server](../dns-name_server/README.md) with `validate`; a program with a resolver of its own hands it
the responses with [validate](validate.md). Go's standard library has no validator (its resolver trusts the AD bit
of a server, if anything); miekg/dns has the pieces to build one.

## Rules

- A handle of one word: copies share the anchors and the cache, and it is safe from many tasks at once. The module's
  resolver uses the process's (the root's anchors, the servers of `/etc/resolv.conf`) unless
  [options](../dns-options.md)`::validator` names one.
- Every constructor makes the validator, so there is no empty one: a moved-from validator is the same validator, a
  move of the word being a copy. A validator takes part in the atomics by its word
  ([atomic](../../core/atomic-handle/README.md)), compared by identity.
- A `fetch` may hold the validator's holder (a program's object that keeps the validator): the cycle is collected
  with them.
- The default anchors are IANA's root keys, KSK-2017 (20326) and KSK-2024 (38696); a program names its own for a
  private tree ([validator::options](../dns-validator-options.md)`::trust_anchors`).
- The verdict rests on the question's chain alone: the qname, its CNAME and DNAME steps, the records of the type at
  the end, and the proofs of that end; any other RRset in the answer section makes it bogus, and the other RRsets
  of the authority and additional sections are not looked at — they are never secure.
- Unsupported algorithms (RSA/SHA-1, RSA past 4096 bits) make a zone insecure, never bogus (RFC 8624).

## How it works

A response is read once (a vector per record) and its chain worked out: each RRset of it verified with its signer's
keys, its canonical form made once for all its RRSIGs; a wildcard expansion with the NSEC or NSEC3 that covers the
next closer name (RFC 4035 §5.3.4, RFC 5155 §8.8); an NXDOMAIN or a NODATA with the denial of the zone that holds the
name; a delegation's NSEC or NSEC3 denying only a DS (RFC 6840 §4.4), and a DS judged on the parent's side of its
cut. The keys come from an iterative chain from the anchor down the delegations, a DS question per label; the
validated DNSKEY sets are kept, under a keyed hash, for their TTL or until their signatures expire, `cache_size`
zones at most, in a CLOCK cache, close to least recently used: a hit marks its zone and moves nothing, and a new
zone in a full cache takes the place of the first unmarked one in turn, the marks it passes cleared; validations of
one zone at once share one fetch (but for a program's `fetch`, whose fetches are not joined, so that a fetch that
validates through the same validator cannot wait for itself; only then are the response's own DS and DNSKEY sets
used). A validation whose keys are all cached decides on
the calling thread, with no task, no copy of the response and no fetch: about 30–46 µs a response of BIND's on an
Apple M-series core, where miekg/dns takes 44–72 µs; the reasons of a failure are made only on failure. One that
lacks keys hands what it has done to a task that fetches them, its checks kept.

Every validation has a budget, whatever the response says (the KeyTrap attacks, CVE-2023-50387): at most 8 RRSIGs
tried for one RRset and 4 keys for one RRSIG, 256 units of signature checks for the whole validation — a key's cost 1
for Ed25519 and P-256, 2 for P-384, for RSA 1, 3 or 4 by a modulus of up to 2048, 3072 or 4096 bits times
`ceil((bits + ones of the exponent) / 19)` — 64 DS and DNSKEY questions, 512 rounds of fetching, 16 CNAME and DNAME
steps, 256 NSEC3 hashes; past a budget it is bogus. NSEC3 of more than 50 iterations is insecure (RFC 9276), and an
NSEC3 opt-out span over the next closer name makes an NXDOMAIN, a wildcard NODATA, a wildcard expansion or a DS
denial insecure at most (RFC 5155 §9.2), as unbound says. A resolver that strips the DNSSEC records is noticed only
from the validator's own question of the root's keys, and then remembered for ten minutes: its answers are insecure.
Nothing in a response chooses the depth of a recursion: the walk is iterative.

## Member types

| Type | Definition |
|---|---|
| `fetch_function` | `function<async::task<expected<vector<byte>, io::error>>(const string& name, dns::type type)>`: the response message to (name, type), as it came, asked with DO and CD set, through a resolver of the program's |
| [options](../dns-validator-options.md) | what it is made with: anchors, negative anchors, its servers or its fetch, its cache's size |
| [result](../dns-validator-result.md) | the verdict of one validation: the security, the reason, the Extended DNS Error, the TTL's cap |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](dns-validator.md) | the root's anchors, or the options' |
| `operator=` | the handle of another validator |
| [validate, async_validate](validate.md) | a response message validated against its question's chain |
| [clear](clear.md) | the keys kept dropped |
| [operator bool](operator_bool.md) | whether it is a validator |
| [operator==](operator_cmp.md) | whether two handles are the same validator |

## Example

A zone signed by BIND's `dnssec-signzone` with one Ed25519 key, served on the loopback, its DS the anchor; the same
answer with an address changed on the way is bogus.

```cpp
#include <sgcl/async.h>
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
    auto a = net::dns::ask("www.example.test.", net::dns::type::a, o).value();
    println("{} {}", a.answers[0].data, a.security == net::dns::security::secure);

    ns.put_zone(net::dns::zone::parse(R"(
$ORIGIN example.test.
@      SOA    ns1 hostmaster 2 3600 600 86400 300
       NS     ns1
       DNSKEY 257 3 15 L7zfwbU4KsKHIQBjFMkRuyUuRx38esRnfVbwAttnJfk=
       RRSIG  DNSKEY 15 2 300 20600101000000 20260101000000 15738 example.test. (
              6ld4Ljh1YCklW+J4O0HHl9X3dzIn00dwMQYpV/kOzI9U+r/MJH2FCGQU
              bJwzW/kol21DU+rqoG4rJPk+/xpLBQ== )
www    A      192.0.2.66
       RRSIG  A 15 3 300 20600101000000 20260101000000 15738 example.test. (
              ToC3VOo+WnK7wUVk23lGPZo9y79JxBM9IVedht6C/aUUF3vLswuuwzF8
              THDirdXT6riYMQ3145CqlLlAD9UcAQ== )
)").value());
    println("{}", net::dns::ask("www.example.test.", net::dns::type::a, o).error().message());
    ns.close();
}
```

Output:

```text
192.0.2.10 true
lookup the RRSIG of www.example.test. A does not verify: DNSSEC validation failed
```

## See also

- [dns::options](../dns-options.md): `dnssec`, `validator`
- [ask, async_ask](../dns/ask.md): an answer with its security
- [dnskey](../dns-dnskey/README.md), [ds](../dns-ds/README.md): the keys and anchors
- [name_server](../dns-name_server/README.md): `validate`, a validating resolver
- `tests/net/dnssec_interop.cpp`: 42 questions over a hierarchy signed by BIND, every verdict compared with `delv`'s
  (and unbound's for the two opt-out answers they disagree on)
- [sgcl::net::dns](../dns/README.md)
