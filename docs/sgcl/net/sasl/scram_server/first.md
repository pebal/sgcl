[sgcl](../../../README.md) › [net](../../README.md) › [sasl](../README.md) › [scram_server](README.md)

# sgcl::net::sasl::scram_server::first

```cpp
expected<string, io::error> first(string_view client_first);
```

The server-first message to the client's first message: the client's nonce extended by the server's (`r=`), the
user's salt (`s=`) and iterations (`i=`). The user's credentials are looked up now; a user `lookup` does not know is
answered as one it knows, with a salt derived from the name, so that a client learns nothing of which users there
are — its proof then never verifies. So are credentials `lookup` gives of another hash, or built field by field
without the hash's sizes of `stored_key` and `server_key`, an empty salt or no iteration. The keys of the credentials
`lookup` gives are moved into plain memory of the exchange's own, never managed, and kept there for
[final](final.md), which drops them.

## Parameters

| Parameter | Description |
|---|---|
| `client_first` | the client-first message |

## Return value

The message. Or `net::errc::sasl_failed`: no GS2 header, a binding the channel has no data for, `y` from a client
the server offered -PLUS to (a downgrade), an authzid that is not `a=` or badly escaped, an extension (`m=`), no `n`
or `r`, a nonce of characters SCRAM forbids, a call out of its turn. `io::errc::closed` after [close](close.md).

## Complexity

Linear in the message.

## Exceptions

What `lookup` throws.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/sasl.h>

using namespace sgcl;

int main() {
    net::sasl::scram_server::options o;
    o.nonce = "server";
    net::sasl::scram_server srv(net::sasl::scram_hash::sha256, [](const string&) {
        return optional<net::sasl::scram_credentials>();
    }, o);
    auto r = srv.first("n,,n=nobody,r=client");
    println("{}", r->substr(0, 15));
    net::sasl::scram_server sha1(net::sasl::scram_hash::sha1, {});
    println("{}", sha1.first("x").error().message());
}
```

Output:

```text
r=clientserver,
SCRAM a client-first message without its GS2 header: SASL authentication failed
```

## See also

- [final](final.md)
- [scram_server](README.md)
