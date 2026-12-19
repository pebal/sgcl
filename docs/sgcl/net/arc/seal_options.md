[sgcl](../../README.md) › [net](../README.md) › [arc](README.md)

# sgcl::net::arc::seal_options

```cpp
#include <sgcl/net/arc.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::arc {
    struct seal_options {
        dkim::canonicalization header = dkim::canonicalization::relaxed;
        dkim::canonicalization body = dkim::canonicalization::relaxed;
        vector<string> headers;
        bool oversign = true;
        optional<time::datetime> time;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::arc::seal_options` is how [seal](seal.md) makes a set: as a DKIM signature is made
([dkim::sign_options](../dkim/sign_options.md)) for its message signature, the seal itself always relaxed.

## Member objects

| Member | Description |
|---|---|
| `header`, `body` | the message signature's [canonicalizations](../dkim/canonicalization.md); relaxed by default |
| `headers` | the fields it signs, From always; empty: DKIM's recommended fields the message has and `DKIM-Signature`. The ARC fields are never signed (a later hop's would change what an older signature selects) |
| `oversign` | each field signed once more than the message has it, so that none can be added after; `true` by default |
| `time` | `t=`; none by default: now |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    auto key = crypto::ed25519::private_key::from_seed(crypto::sha256::of("the list's key"));
    net::dkim::signer s("lists.example.org", "arc1", key->to_pem().as_span());
    net::smtp::authentication_results ar("lists.example.org; spf=pass smtp.mailfrom=example.com");
    string m = "From: alice@example.com\r\nTo: list@lists.example.org\r\n"
               "Subject: Hi\r\n\r\nHello.\r\n";
    net::arc::seal_options o;
    o.headers.push_back("subject");
    o.time = time::datetime::from_unix(1700000000, time::zone::utc());
    string sealed = net::arc::seal(m, s, ar, net::arc::status::none, o).value();
    std::string_view v = sealed.as_string_view();
    size_t at = v.find("t=");
    println("{}", v.substr(at, v.find(';', at) - at));
    string unfolded = sealed.replace("\r\n\t", "");
    println("{}", unfolded.as_string_view().find("h=from:from:subject:subject;") != std::string_view::npos);
}
```

Output:

```text
t=1700000000
true
```

## See also

- [seal](seal.md)
- [arc](README.md)
