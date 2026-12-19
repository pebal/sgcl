[sgcl](../README.md) › [crypto](README.md) › [pkcs11](pkcs11.md)

# sgcl::crypto::pkcs11::uri_options

```cpp
#include <sgcl/crypto/pkcs11.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::pkcs11 {
    struct uri_options {
        bool allow_module_path = false;
    };
}
```

`sgcl::crypto::pkcs11::uri_options` is how [private_key::from_uri](pkcs11-private_key/from_uri.md)'s form without a
module treats a URI: whether the library its `?module-path=` names is loaded and run in this process. Off by default,
since a URI that comes from outside (a configuration file, a request) would otherwise choose the code the program runs:
such a URI is `errc::unsupported`, the message naming `uri_options::allow_module_path`, and nothing is loaded. Set, the
`module-path` is taken as it is, never searched for: one that is not an absolute path (an empty one among them: an empty
`module-path` is given, not absent), or that holds a NUL (a `%00` decoded), is `errc::malformed`, by design, and the
library is loaded by that path alone, never through the dynamic loader's search of a bare name (macOS's looks in the
working directory too) or a join to the working directory. The form that takes the program's own
[module](pkcs11-module/README.md) needs no option and is the one to prefer.

## Member objects

| Member | Description |
|---|---|
| `allow_module_path` | the URI's `module-path`, an absolute path, loaded and run: `true` for a URI the program trusts as it trusts its own code; `false` by default |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string uri = "pkcs11:token=signing;object=invoices?module-path=/nonexistent/libpkcs11.so";
    auto refused = crypto::pkcs11::private_key::from_uri(uri, {});
    println("{}", refused.error().code() == crypto::errc::unsupported);

    // allowed, the library is loaded: here there is none at that path
    auto tried = crypto::pkcs11::private_key::from_uri(uri, {}, {.allow_module_path = true});
    println("{}", tried.error().code() == crypto::errc::unavailable);
}
```

Output:

```text
true
true
```

## See also

- [private_key::from_uri](pkcs11-private_key/from_uri.md): what takes it
- [module::load](pkcs11-module/load.md): a module the program loads itself
- [sgcl::crypto::pkcs11](pkcs11.md)
