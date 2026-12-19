[sgcl](../../README.md) › [crypto](../README.md) › [jose](../jose.md) › [jwk_set](README.md)

# sgcl::crypto::jose::jwk_set::parse

```cpp
static expected<jwk_set, error> parse(string_view text) noexcept;            // (1)
static expected<jwk_set, error> parse(const secret_bytes& text) noexcept;    // (2)
```

The keys of a JWK Set's JSON, `{"keys":[…]}`, each read as [jwk::parse](../jose-jwk/parse.md) reads one (private
members straight into plain memory). A key of a `kty` or a curve the module does not have is passed over (RFC 7517
§5); the other members of the object are ignored.

The text is read where it lies and not kept: (1) takes it as a [string_view](../../core/aliases.md), which every text
converts to, so a literal or a `std::string` is not made a `string` at the call and no copy of it is made there. The
private members are decoded from where they lie into zeroing storage; the public ones are copied into each key's
[parameters](../jose-jwk/parameters.md), a JSON the key keeps. A [secret_text](../secret_text/README.md) is given as its
[as_string_view](../secret_text/as_string_view.md), a [secret_bytes](../secret_bytes/README.md) to (2).

## Parameters

| Parameter | Description |
|---|---|
| `text` | the JSON: any text, or a private set's in a secret_bytes |

## Return value

The set, or an error: `errc::malformed` for text that is not one JSON object with an array `keys`, and the error of
a key that does not read for any other reason than its kind.

## Complexity

Linear in the length of the text, and the check of each key.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto set = crypto::jose::jwk_set::parse(R"({"keys":[
        {"kty":"OKP","crv":"Ed25519","kid":"a","x":"11qYAYKxCrfVS_7TyWQHOg7hcvPapiMlrwIaaPcHURo"},
        {"kty":"EC","crv":"secp256k1","kid":"b","x":"AA","y":"AA"}]})");
    println("{} {}", set->size(), (*set)[0].kid());
}
```

Output:

```text
1 a
```

## See also

- [to_json](to_json.md): the other way
- [sgcl::crypto::jose::jwk_set](README.md)
