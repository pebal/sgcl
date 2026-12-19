[sgcl](../../../README.md) › [net](../../README.md) › [sasl](../README.md) › [scram_server](README.md)

# sgcl::net::sasl::scram_server::scram_server

```cpp
scram_server(scram_hash h,                                                         // (1)
             function<optional<scram_credentials>(const string& user)> lookup);
scram_server(scram_hash h,                                                         // (2)
             function<optional<scram_credentials>(const string& user)> lookup,
             const options& o);
scram_server(const scram_server& other);                                           // (3)
```

1. An exchange of the hash, a user's [credentials](../scram_credentials/README.md) given by `lookup` once the
   client names the user; no channel to bind.
2. The same with the [options](../scram_server-options.md): the channel's data of both bindings, whether -PLUS was
   offered, the server's nonce.
3. The same exchange: a copy shares it.

## Parameters

| Parameter | Description |
|---|---|
| `h` | SHA-1 or SHA-256 |
| `lookup` | the stored credentials of a user; nullopt for one it does not know |
| `o` | the options |
| `other` | the exchange to share |

## Complexity

Constant.

## Exceptions

What the copy of `lookup` throws.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/sasl.h>

using namespace sgcl;

int main() {
    net::sasl::scram_server srv(net::sasl::scram_hash::sha256, [](const string& user) {
        // the keys made at each lookup, none held in the closure
        return user == "user" ? optional(net::sasl::scram_credentials::derive("pencil")) : nullopt;
    });
    net::sasl::scram_client c(net::sasl::scram_hash::sha256, "user", "pencil");
    auto server_first = srv.first(c.first());
    auto server_final = srv.final(c.final(*server_first)->as_string_view());
    println("{} {}", srv.authenticated(), srv.user());
    println("{}", c.verify(*server_final).has_value());
}
```

Output:

```text
true user
true
```

## See also

- [first](first.md)
- [scram_server](README.md)
