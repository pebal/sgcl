[sgcl](../../README.md) › [net](../README.md) › [http](README.md) › [webhook](webhook.md)

# sgcl::net::http::webhook::make_secret

```cpp
crypto::secret_text make_secret();
```

Makes a new symmetric secret as Standard Webhooks writes one: `whsec_` and the base64 of 32 random bytes of crypto's
generator, 50 characters in all. The sender keeps it and gives it to the receiver once, out of band; both pass the whole
text to [sign](webhook-sign.md), [send](webhook-send.md) and [verify](webhook-verify.md). The secret is a
[crypto::secret_text](../../crypto/secret_text/README.md): its text is made in storage zeroed when it goes and handed
over without a copy, never in a string.

## Parameters

None.

## Return value

The secret, a `crypto::secret_text`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    crypto::secret_text secret = net::http::webhook::make_secret();
    println("{} {}", secret.as_string_view().starts_with("whsec_"), secret.size());
}
```

Output:

```text
true 50
```

## See also

- [sgcl::net::http::webhook](webhook.md)
