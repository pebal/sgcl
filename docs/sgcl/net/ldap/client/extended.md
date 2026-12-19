[sgcl](../../../README.md) › [net](../../README.md) › [ldap](../README.md) › [client](README.md)

# sgcl::net::ldap::client::extended, async_extended

```cpp
expected<pair<string, vector<byte>>, io::error> extended(const string& oid,                                    // (1)
                                                         const slice<const byte>& value = {}) const;
async::task<expected<pair<string, vector<byte>>, io::error>> async_extended(string oid,                        // (2)
                                                                            vector<byte> value = {}) const;
```

ExtendedRequest (RFC 4511 §4.12): the operation of the OID with its value, as the operation defines it (BER
mostly); the response's name and value. [who_am_i](who_am_i.md) and [start_tls](start_tls.md) are two of them
with their own functions.

`extended` waits on the calling thread; a task awaits `async_extended`.

## How it works

The operation's intermediate responses (RFC 4511 §4.13), which a server may send under its id before the answer, are
counted, never kept: no result carries them. Past 100 000 of them or 256 MiB of their messages (the defaults of a
[search_request](../search_request.md)'s `max_entries` and `max_bytes`) the call answers `errc::limit_exceeded` at
once, without waiting for the last message, and sends an AbandonRequest for the operation; what the server still
sends under its id is dropped, and the session goes on. [start_tls](start_tls.md), which cannot be abandoned, ends
the session instead. Each costs a count and a subtraction; a server never decides how much of the client's memory
the operation takes.

The bounds are fixed and the responses' contents never reach the program. That holds while every extended operation
the program uses answers in its last message alone; an operation that hands data out through intermediate responses,
or sends more of them than the bounds, cannot be used through this call. Lifting it takes a form of the call that
hands each response to the program, with bounds of its own, as a search takes its `max_entries` and `max_bytes`.

## Parameters

| Parameter | Description |
|---|---|
| `oid` | the operation: "1.3.6.1.4.1.4203.1.11.3" |
| `value` | its request value; empty: none |

## Return value

The response's name (an OID, often empty) and value; the server's refusal as its code (`errc::protocol_error` for an
operation it does not know); `errc::limit_exceeded` past 100 000 intermediate responses or 256 MiB of their
messages, the operation abandoned and the session going on.

## Complexity

A round trip; a count per intermediate response.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ldap.h>

using namespace sgcl;

int main() {
    net::ldap::client::options o;
    o.security = net::ldap::security::none;  // slapd on this machine, no TLS
    net::ldap::client c = net::ldap::client::connect("ldap://localhost:3890", o).value();
    c.bind("cn=admin,dc=example,dc=com", "secret").value();
    auto r = c.extended("1.3.6.1.4.1.4203.1.11.3").value();  // Who am I? (RFC 4532)
    println("{}", string(r.second));
}
```

Output:

```text
dn:cn=admin,dc=example,dc=com
```

## See also

- [who_am_i](who_am_i.md)
- [client](README.md)
