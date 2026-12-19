[sgcl](../../../README.md) › [net](../../README.md) › [oidc](../README.md) › [bearer_auth](README.md)

# sgcl::net::oidc::bearer_auth::bearer_auth

```cpp
bearer_auth(const provider& p, const options& o);                                          // (1)
bearer_auth(const crypto::jose::jwk_set& keys, const string& issuer, const options& o);    // (2)
bearer_auth(const oauth2::config& introspection, const options& o);                        // (3)
```

1. JWT access tokens of the provider: its issuer, the keys of its JWKS, fetched at the first token and again when a
   token names a key the set lacks (at most once a minute).
2. JWT access tokens of `issuer` signed by keys of the program's.
3. Any token asked about at the introspection endpoint of the config (RFC 7662), the resource server
   authenticated by its client credentials.

## Parameters

| Parameter | Description |
|---|---|
| `p` | the provider ([provider::discover](../provider/discover.md)) |
| `keys` | the keys tokens are signed by |
| `issuer` | the `iss` of the tokens |
| `introspection` | the resource server's client credentials and the endpoint |
| `o` | the audience, the scopes, the leeway, the realm |

## Complexity

Constant.

## Exceptions

- (1–2) `invalid_argument` for options without the `audience`: a JWT whose `aud` is not checked would be any token of
  the issuer's, for any resource (RFC 9068 §4); and for an empty `issuer` (of the provider, or given), whose tokens
  would be taken of any issuer.
- (3) `invalid_argument` for a config without an introspection endpoint.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/oauth2.h>
#include <sgcl/net/oidc.h>

using namespace sgcl;

int main() {
    net::oauth2::config c;
    try {
        net::oidc::bearer_auth auth(c, {});
    } catch (const invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
sgcl::net::oidc::bearer_auth: the config has no introspection endpoint
```

## See also

- [bearer_auth::options](../bearer_auth-options.md)
- [bearer_auth](README.md)
