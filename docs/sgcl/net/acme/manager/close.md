[sgcl](../../../README.md) › [net](../../README.md) › [acme](../README.md) › [manager](README.md)

# sgcl::net::acme::manager::close

```cpp
void close() const;
```

The renewals stopped, and nothing obtained any more: what is held is still served, a name without a certificate is
`io::errc::closed`. A manager that lives as long as its server needs no close; one of a test, or of a server that
stops, closes, so that no renewal waits in the background. The identities it holds are not closed: their keys are
zeroed when the collector takes them ([Rules](README.md#rules)). The secrets of its options are zeroed: the
[credentials](../../http/credentials.md) of the ACME client's HTTP client, in the options and in the ACME client the
manager made, with the protection spaces its pool kept for them, and the external account's MAC key (zeroed already
once the account is registered: it serves that one binding). The account's key the manager made itself, or read from
its cache, is closed ([account_key::close](../account_key/close.md)): its private key zeroed. An attempt that failed
closes its key before it returns the error, a cache that could not be written and a registration refused among them,
so that the key of every attempt is closed, not only the last's; a `key` of the options stays the program's, open
until the program closes it. An ACME client whose registration failed, or was broken
off by this call, is never kept: its copy of the credentials and its spaces go when the registration fails, before
the error is returned. A request of the ACME client after it, a renewal broken
off among them, fails with `io::errc::closed`. A client of the program that shares the pool and holds the same
credentials answers its next 401 again: one more round trip.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the protection spaces of the HTTP client's pool (256 at most).

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/acme.h>

using namespace sgcl;

int main() {

    net::acme::test_server ca({.skip_validation = true});
    net::acme::manager certificates({"example.com", "www.example.com"},
                                    {.directory_url = ca.directory_url(), .accept_terms = true});

    certificates.certificate("example.com");
    certificates.close();
    println("{}", certificates.certificate("example.com").has_value());
    println("{}", certificates.certificate("www.example.com").error().code() == io::errc::closed);
}
```

Output:

```text
true
true
```

## See also

- [sgcl::net::acme::manager](README.md)
