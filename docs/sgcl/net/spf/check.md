[sgcl](../../README.md) › [net](../README.md) › [spf](README.md)

# sgcl::net::spf::check, async_check

```cpp
result check(const ip_address& client, const string& sender, const string& helo,    // (1)
             const options& o = {});
async::task<result> async_check(ip_address client, string sender, string helo,      // (2)
                                options o = {}) noexcept;
result check(const query& q, const options& o = {});                                // (3)
async::task<result> async_check(query q, options o = {}) noexcept;                  // (4)
```

RFC 7208's `check_host()` for a message's sender: the `v=spf1` record of the sender's domain read, its terms
evaluated in order against the client's address, the first that matches deciding with its qualifier (`+` pass, `-`
fail, `~` softfail, `?` neutral), `redirect=` followed when none does, `neutral` when nothing decides. `include:`
evaluates another domain's record, its pass a match; a fail's explanation is read from `exp=`'s TXT record.

The null sender (`""`) is checked as `postmaster@` the HELO name (§2.4), a sender without a local part as
`postmaster@` its domain; HELO by itself (§2.3) by giving the HELO name as the sender. An IPv4 address mapped into
IPv6 is checked as IPv4. A domain that is no name, or of one label, is `none` with no lookup. The target of `a`,
`mx` or `exists` that is no domain once its macros are expanded (an empty label of `%{l}`, one label) matches
nothing and asks nothing, rather than a `temperror` that would defer the mail again and again. A name under `.local`
in a record is not asked of the link by multicast DNS, where anyone could answer it: it is not found, a void lookup.
The options' `timeout` bounds each lookup too: a server that does not answer takes the time left of the check, not
the resolver's timeout times its attempts.

- (1–2) The client, the sender and the HELO name given in that order.
- (3–4) The same three named in a [query](query.md): `check({.client = …, .sender = …, .helo = …})`. Two names in
  a row read alike, and a check with the sender and the HELO name swapped is a check of another domain, with no
  error to say so.

`check` waits on the calling thread; a task awaits `async_check`.

## Parameters

| Parameter | Description |
|---|---|
| `client` | the address of the host that sends: the SMTP client's |
| `sender` | MAIL FROM's address, `"user@example.com"`; `""` for the null sender |
| `helo` | the HELO or EHLO name, for the null sender and for `%{h}` |
| `q` | the client, the sender and the HELO name by name, as above |
| `o` | the resolver, the time, the limits, the receiver's name for `%{r}` |

## Return value

The [result](result.md); its status `temperror` or `permerror` for what went wrong.

## Complexity

A TXT lookup for each record read, and the lookups of its terms: at most ten terms that ask DNS (`include`, `a`,
`mx`, `ptr`, `exists`, `redirect`), each `mx` and `ptr` at most ten names more.

## Exceptions

- `check`: `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- `async_check`: none.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::spf::result r = net::spf::check({.client = net::ip_address("192.0.2.25"),
                                          .sender = "alice@example.com",
                                          .helo = "mail.example.com"});
    println("{} for {} ({})", net::spf::to_string(r.status), r.domain, r.mechanism);
}
```

Sample output:

```text
fail for example.com (-all)
```

The same check with the three given in order (1):

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ip_address client("192.0.2.25");
    net::spf::result r = net::spf::check(client, "alice@example.com", "mail.example.com");
    println("{} for {} ({})", net::spf::to_string(r.status), r.domain, r.mechanism);
}
```

Sample output:

```text
fail for example.com (-all)
```

## See also

- [query](query.md), [result](result.md), [options](options.md)
- [smtp::check_sender](../smtp/check_sender.md)
- [spf](README.md)
