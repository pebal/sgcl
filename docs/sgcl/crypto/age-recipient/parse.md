[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [recipient](README.md)

# sgcl::crypto::age::recipient::parse

```cpp
static expected<recipient, error> parse(string_view text);
```

A recipient of text that came with data, a config file or a command line: `age1…` in Bech32 (one case throughout),
or an OpenSSH public-key line, its type, its base64 and an optional comment. Spaces and a line's end around it are
ignored.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the recipient's text |

## Return value

The recipient, or an [error](../error/README.md): [errc::invalid_key](../errc.md) for text that is no recipient
or a key that is not one, [errc::unsupported](../errc.md) for an SSH key of another type or an RSA key under 2048 bits.

## Complexity

Linear in the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto ok = crypto::age::recipient::parse(crypto::age::identity::generate().to_recipient().to_string());
    println("{}", ok.has_value());
    auto dsa = crypto::age::recipient::parse("ssh-dss AAAAB3NzaC1kc3MAAAA");
    println("{}", dsa.error().message());
}
```

Output:

```text
true
age: an ssh public key that is not base64
```

## See also

- [(constructor)](age-recipient.md): the same, throwing
- [to_string](to_string.md): the other way
- [sgcl::crypto::age::recipient](README.md)
