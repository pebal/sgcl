[sgcl](../../README.md) › [crypto](../README.md) › [jose](../jose.md) › [jwk](README.md)

# sgcl::crypto::jose::jwk::to_private_json

```cpp
secret_text to_private_json() const;
```

The JWK as compact JSON with its private members (`d`; RSA's `d`, `p`, `q`, `dp`, `dq`, `qi`; an oct key's `k`) after
the public ones, written in plain memory: a [secret_text](../secret_text/README.md), text that is a secret, zeroed
when it goes, never managed memory. It is read where it is used, `as_string_view()` for [parse](parse.md),
`as_span()` for [io::write_file](../../io/write_file.md) with permissions 0600. Of a public key, the same text as
[to_json](to_json.md).

## Parameters

None.

## Return value

The JSON, in a `secret_text`.

## Complexity

Linear in the size of the key.

## Exceptions

`std::logic_error` for a key after [close](close.md).

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::jose::jwk::symmetric(crypto::secret_text("0123456789abcdef").as_span());
    auto json = key.to_private_json();
    println("{}", json.as_string_view());
}
```

Output:

```text
{"kty":"oct","k":"MDEyMzQ1Njc4OWFiY2RlZg"}
```

## See also

- [parse](parse.md): the other way
- [sgcl::crypto::jose::jwk](README.md)
