[sgcl](../README.md) › [crypto](README.md) › [webauthn](webauthn.md)

# sgcl::crypto::webauthn::credential_id

```cpp
expected<vector<byte>, error> credential_id(string_view response_json);
```

The id of the credential a login's answer is of (its rawId, checked equal to its id): what the site finds the stored
credential by before [verify_authentication](webauthn-verify_authentication.md). Nothing is verified yet.

## Parameters

| Parameter | Description |
|---|---|
| `response_json` | the browser's answer, its JSON text, read where it lies and not kept |

## Return value

The id, or an [error](error/README.md) of [errc::malformed](errc.md).

## Complexity

Linear in the answer's size.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto id = crypto::webauthn::credential_id("{\"type\":\"public-key\",\"id\":\"AQID\",\"rawId\":\"AQID\"}");
    println(encoding::hex::encode(id.value()));
}
```

Output:

```text
010203
```

## See also

- [verify_authentication](webauthn-verify_authentication.md): the verification
- [sgcl::crypto::webauthn](webauthn.md)
