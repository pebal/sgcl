[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [identity](README.md)

# sgcl::crypto::age::identity::parse

```cpp
static expected<identity, error> parse(span<const byte> text);
```

The X25519 identity of a key file's text: the first line that is not empty and does not begin with `#` (age-keygen
writes the time and the public key as comments above it), `AGE-SECRET-KEY-1…` in Bech32. Give it the file's bytes
as [read_secret](../read_secret.md) reads them.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the key file's bytes |

## Return value

The identity, or an [error](../error/README.md) of [errc::invalid_key](../errc.md).

## Complexity

Linear in the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

#include <algorithm>

using namespace sgcl;

int main() {
    auto id = crypto::age::identity::generate();
    crypto::secret_bytes line = id.to_secret_text().into_bytes();

    // a key file as age-keygen writes it: two comments, then the identity
    const string comments = "# created: today\n# public key: ...\n";
    crypto::secret_bytes file(comments.size() + line.size());
    std::ranges::copy(comments.as_span(), file.as_span().begin());
    std::ranges::copy(line.as_span(), file.as_span().begin() + comments.size());

    auto read = crypto::age::identity::parse(file);
    println("{}", read->to_recipient() == id.to_recipient());
    const crypto::secret_text bad = "AGE-SECRET-KEY-1XXX";
    println("{}", crypto::age::identity::parse(bad.as_span()).error().message());
}
```

Output:

```text
true
age: not an X25519 identity (AGE-SECRET-KEY-1…)
```

## See also

- [to_secret_text](to_secret_text.md): the other way
- [sgcl::crypto::age::identity](README.md)
