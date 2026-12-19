[sgcl](../../../README.md) › [net](../../README.md) › [sasl](../README.md) › [scram_credentials](README.md)

# sgcl::net::sasl::scram_credentials::parse

```cpp
static expected<scram_credentials, io::error> parse(string_view text) noexcept;
```

Credentials of RFC 5803's text, as [to_string](to_string.md) writes them. The text is read where it lies, as a
[string_view](../../../core/aliases.md), and not kept: the keys are decoded from it straight into the credentials'
[secret_bytes](../../../crypto/secret_bytes/README.md), each of exactly the hash's size, so no copy of them is made
on the way. The [secret_text](../../../crypto/secret_text/README.md) of `to_string` is given as its
[as_string_view](../../../crypto/secret_text/as_string_view.md).

## Parameters

| Parameter | Description |
|---|---|
| `text` | `SCRAM-SHA-1$…` or `SCRAM-SHA-256$<iterations>:<salt>$<StoredKey>:<ServerKey>` |

## Return value

The credentials. Or `net::errc::sasl_failed`: another mechanism, iterations that are not 1 to 2³²−1, an empty salt, base64 that is not, keys not of the hash's size. The error never holds the text, whose keys are secrets: its path is a fixed sentence.

## Complexity

Linear in the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/sasl.h>

using namespace sgcl;

int main() {
    auto c = net::sasl::scram_credentials::derive("pencil");
    auto back = net::sasl::scram_credentials::parse(c.to_string().as_string_view());
    println("{} {}", back->iterations, back->stored_key == c.stored_key);
    auto other = net::sasl::scram_credentials::parse("SCRAM-SHA-512$1:AA==$AA==:AA==");
    println("{}", other.has_value());
}
```

Output:

```text
4096 true
false
```

## See also

- [to_string](to_string.md)
- [scram_credentials](README.md)
