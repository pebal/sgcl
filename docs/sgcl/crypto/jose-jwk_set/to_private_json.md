[sgcl](../../README.md) › [crypto](../README.md) › [jose](../jose.md) › [jwk_set](README.md)

# sgcl::crypto::jose::jwk_set::to_private_json

```cpp
secret_text to_private_json() const;
```

The set's JSON with every key's private members ([jwk::to_private_json](../jose-jwk/to_private_json.md)), oct keys
included, in plain memory: a [secret_text](../secret_text/README.md), text that is a secret, zeroed when it goes,
never managed memory, read where it is used through `as_string_view()` or `as_span()`.

## Parameters

None.

## Return value

The JSON, in a `secret_text`.

## Complexity

Linear in the size of the keys.

## Exceptions

`std::logic_error` when a key of the set was closed ([close](close.md), the key's own
[close](../jose-jwk/close.md)).

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::jose::jwk_set set{
        crypto::jose::jwk::symmetric(crypto::secret_text("0123456789abcdef").as_span(),
                                     {.kid = "k"})};
    auto json = set.to_private_json();
    println("{}", json.as_string_view());
}
```

Output:

```text
{"keys":[{"kty":"oct","kid":"k","k":"MDEyMzQ1Njc4OWFiY2RlZg"}]}
```

## See also

- [parse](parse.md): the other way
- [sgcl::crypto::jose::jwk_set](README.md)
