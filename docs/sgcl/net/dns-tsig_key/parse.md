[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [tsig_key](README.md)

# sgcl::net::dns::tsig_key::parse

```cpp
static expected<tsig_key, io::error> parse(string_view text);
```

Reads a key from the text the tools give it: BIND's clause `key "update-key." { algorithm hmac-sha256; secret "…"; };`
(what `tsig-keygen` prints, what `named.conf` and `nsupdate -k` hold; comments and white space as BIND allows them),
or `nsupdate -y`'s `[hmac-sha256:]update-key.:base64`. The algorithm is `hmac-sha256` when the text names none.

The text is read where it lies and not kept: it is taken as a [string_view](../../core/aliases.md), which every text
converts to, so a literal or a `std::string` is not made a string at the call and no copy of it is made there. The
clause's words are read in place, and the secret is decoded from where it lies straight into zeroing storage
([crypto::secret_bytes](../../crypto/secret_bytes/README.md)) and from there copied into the key: no other copy of
the secret's text or bytes is made, in plain or managed memory. The key keeps its name as written, its algorithm, and
the secret's bytes outside the managed heap, zeroed by [close](close.md) for every copy of the key. A
[secret_text](../../crypto/secret_text/README.md) is given as its
[as_string_view](../../crypto/secret_text/as_string_view.md), as what [to_string](to_string.md) gives back is:
`parse(key.to_string().as_string_view())`.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the clause or the `-y` text, 16 KB at most |

## Return value

The key, or `net::errc::invalid_tsig_key` ("invalid TSIG key") with the reason in its path: not a clause nor a `-y` text, an algorithm not
offered (`hmac-md5` among them), a secret that is not base64, a name that is not a domain name.

## Complexity

Linear in the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    auto key = net::dns::tsig_key::parse("hmac-sha512:transfer-key.:c2VjcmV0");
    println("{} {}", key->name(), key->algorithm() == net::dns::tsig_algorithm::hmac_sha512);
    println("{}", net::dns::tsig_key::parse("hmac-md5:old.:c2VjcmV0").error().message());
}
```

Output:

```text
transfer-key. true
parse tsig key an algorithm not offered (hmac-sha256, -sha384, -sha512, -sha224, -sha1): invalid TSIG key
```

## See also

- [to_string](to_string.md): the other way
- [tsig_key](README.md)
