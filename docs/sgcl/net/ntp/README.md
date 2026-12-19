[sgcl](../../README.md) › [net](../README.md) › ntp

# sgcl::net::ntp

```cpp
#include <sgcl/net/ntp.h>   // namespace sgcl::net::ntp
```

SNTP (RFC 4330, the client's part of NTPv4, RFC 5905) and NTS (RFC 8915): one [query](query.md) of a time server and what its answer
says of this machine's clock — the offset to add to it, the round trip's delay, the server's stratum and reference.
Go has no NTP client in its standard library; the module asks a server as `sntp` does and leaves the clock alone.
A [server](server/README.md) answers clients from this machine's clock, with the stratum and reference the
program gives it: a time server for a network of its own.

Both sides speak Network Time Security (RFC 8915), which plain NTP lacks: a key exchange over TLS 1.3 gives a client
keys and cookies, and its queries and the server's answers are then authenticated with AES-SIV
([crypto::aes_siv](../../crypto/aes_siv/README.md)), so a machine in the path can no longer move a clock. A
[client](client/README.md) keeps the keys and the cookies for its many queries, as chrony does; the server keeps
nothing per client, its cookies sealed under [cookie_keys](cookie_keys/README.md) carrying each client's keys back
to it. Cloudflare's `time.cloudflare.com` and chrony speak it.

## The rules

1. A server is `"host[:123]"`; `pool.ntp.org` when none is named.
2. The query's transmit timestamp carries random low bits, and an answer is taken only when its originate timestamp
   is that one (RFC 5905 §9.1): a stray or a forged datagram is passed over.
3. A server that says to go away or to ask less often (stratum 0, a Kiss-o'-Death) is `errc::kiss_of_death`, its
   code ("RATE", "DENY", "RSTR") in the error's path; one whose clock is not set is `errc::unsynchronized`.
4. The timestamps are read in the era nearest this clock: the rollover of 2036 reads right.
5. With [options](options.md)`::nts` an answer is taken only when it authenticates under the keys of the key
   exchange (its Unique Identifier the query's, its authenticator opening under the server-to-client key); anything
   else is passed over while the wait goes on. A server's NTS NAK drops the cookies and makes one new key exchange;
   key exchanges that fail are spaced out (RFC 8915 §4.2).

## Functions

| Function | Header | Description |
|---|---|---|
| [category](category.md) | `ntp.h` | the error category of `errc`, named `"ntp"` |
| [make_error_code](make_error_code.md) | `ntp.h` | an `errc` as an `error_code` |
| [query, async_query](query.md) | `ntp.h` | a server's answer and this clock's offset |

## Classes

| Class | Header | Description |
|---|---|---|
| [client](client/README.md) | `ntp.h` | a client of one server for many queries: NTS's keys and cookies kept |
| [cookie_keys](cookie_keys/README.md) | `ntp.h` | the keys an NTS server seals its cookies under, shared by the servers of a pool |
| [options](options.md) | `ntp.h` | the timeout, the stop and NTS of a query |
| [response](response.md) | `ntp.h` | what a server answered: offset, delay, stratum, reference |
| [server](server/README.md) | `ntp.h` | an SNTP server answering from this machine's clock, and NTS's key exchange |

## Enumerations

| Enumeration | Header | Description |
|---|---|---|
| [errc](errc.md) | `ntp.h` | the refusals of a server's answer, the failures of NTS |

## See also

- [ping](../ping.md)
- [time::datetime](../../time/datetime/README.md)
- [Benchmarks](../benchmarks.md)
- RFC 4330, RFC 5905, RFC 8915; `tests/net/ntp/` (an SNTP server of Python's; NTS against chrony 4.9 both ways)
