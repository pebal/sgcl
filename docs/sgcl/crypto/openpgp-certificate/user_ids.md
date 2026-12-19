[sgcl](../../README.md) › [crypto](../README.md) › [openpgp](../openpgp.md) › [certificate](README.md)

# sgcl::crypto::openpgp::certificate::user_ids

```cpp
vector<string> user_ids() const;
```

Returns the user IDs whose certifications verified, the primary user ID first and the others in their order:
`"Ada <ada@example.org>"`. A user ID whose certification did not verify is not here, and [problems](problems.md) says
so.

## Parameters

None.

## Return value

The user IDs; none for a certificate without one.

## Complexity

Linear in the user IDs.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::openpgp::secret_key::generate(
        {.user_ids = {"Ada <ada@example.org>", "Ada Lovelace <ada@work.example>"}});
    for (const auto& id : key.public_certificate().user_ids()) {
        println("{}", id);
    }
}
```

Output:

```text
Ada <ada@example.org>
Ada Lovelace <ada@work.example>
```

## See also

- [key_options](../openpgp-key_options.md): the user IDs of a key made
- [sgcl::crypto::openpgp::certificate](README.md)
