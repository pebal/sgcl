[sgcl](../../README.md) › [net](../README.md) › [dns](README.md)

# sgcl::net::dns::ask, async_ask

```cpp
static expected<answer, io::error> ask(const string& name, dns::type t);                            // (1)
static expected<answer, io::error> ask(const string& name, dns::type t, const options& o);          // (2)
static async::task<expected<answer, io::error>> async_ask(string name, dns::type t,                 // (3)
                                                          async::stop_token stop = {}) noexcept;
static async::task<expected<answer, io::error>> async_ask(string name, dns::type t, options o,      // (4)
                                                          async::stop_token stop = {}) noexcept;
```

Any question, answered as the server answered it: the [answer](../dns-answer.md) — its rcode and its three sections
as [records](../dns-record/README.md) — of a question of any [type](../dns-type.md), what miekg/dns's `Exchange`
gives through a resolver and Go's resolver has no call for. NXDOMAIN and NODATA are answers, their rcode and no
records, not errors. A chain of CNAMEs or DNAMEs the server left unfinished (an authoritative server's alias into a
zone it does not have) is asked on from its end, as the lookups do, the answers joined. RRSIG, NSEC and NSEC3
records are left out of the sections unless the type asked is one of them.

With [options](../dns-options.md)`::dnssec` the answer is validated ([validator](../dns-validator/README.md)) and its
`security` says what validation found of the answer section — the question's chain — and of the proof of a
denial; the other records of the authority and additional sections are not validated. A bogus answer is an error.

- (1, 3) The servers of `/etc/resolv.conf`; (2, 4) those of `o` and its other settings.
- (1–2) Wait on the calling thread; (3–4) the same for a task, a stop of `stop` ending it with `ECANCELED`.

## How it works

A question is the resolver's: a socket of its own over UDP (TCP when the answer is truncated), TLS or HTTPS, a random
id, the answer read into records once. With `dnssec` it is asked with DO and CD set (RFC 4035 §4.9.3) and the
response message handed to the validator before it is read: an answer of cached keys costs no task and no fetch.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the name asked; absolute with its trailing dot, else through the search list |
| `t` | the type asked |
| `o` | the servers, the waits, `dnssec` and its `validator` ([dns::options](../dns-options.md)) |
| `stop` | ends the question when stopped; none by default |

## Return value

The [answer](../dns-answer.md), or the [io::error](../../io/error/README.md): a name that is none
(`net::errc::host_not_found`), the transport's errors as [lookup_mx](lookup_mx.md) has them, a server's SERVFAIL
(`server_failure`), its other refusals and an answer that does not read (`server_misbehaving`);
with `dnssec` a bogus answer, `net::errc::dnssec_bogus` with the reason in the error's path, and for an indeterminate
one the error of the fetch that failed.

## Complexity

One question per server and attempt until one answers, a question more for each link of an unfinished chain (16 at
most); with `dnssec`, what [validate](../dns-validator/validate.md) costs.

## Exceptions

- (1–2) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (3–4) None.

## Example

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
@     SOA   ns1 hostmaster 1 3600 600 86400 300
      NS    ns1
      MX    10 mail
ns1   A     127.0.0.1
www   A     192.0.2.10
)").value());
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    async::go(ns.async_serve(u));
    net::dns::options o = {.servers = {u.local_endpoint().to_string()}};
    auto mx = net::dns::ask("example.test.", net::dns::type::mx, o).value();
    println("{}", mx.answers[0].data);
    auto none = net::dns::ask("nope.example.test.", net::dns::type::a, o).value();
    bool soa = none.authority[0].type == net::dns::type::soa;
    println("{} {} {}", to_string(none.rcode), none.answers.size(), soa);
    auto a = net::dns::ask("www.example.test.", net::dns::type::a, o).value();
    println("{}", a.security == net::dns::security::unchecked);
    ns.close();
}
```

Output:

```text
10 mail.example.test.
NXDOMAIN 0 true
true
```

## See also

- [answer](../dns-answer.md): what it gives
- [validator](../dns-validator/README.md), [security](../dns-security.md): DNSSEC
- [lookup_mx, async_lookup_mx](lookup_mx.md) and the other lookups: the records of one type, typed
- [sgcl::net::dns](README.md)
