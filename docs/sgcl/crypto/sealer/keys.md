[sgcl](../../README.md) › [crypto](../README.md) › [sealer](README.md)

# sgcl::crypto::sealer::keys

```cpp
vector<key_info> keys() const;
```

Returns the keys of the set, the primary first and the others in their order, each as a [key_info](../sealer-key_info.md):
its id, when it was made, whether it is the primary. The keys themselves are not given out; the set is kept by
[export_keys](export_keys.md) or [to_keyring](to_keyring.md).

## Parameters

None.

## Return value

One `key_info` per key.

## Complexity

Linear in the keys.

## Exceptions

`logic_error` after [close](close.md).

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto keys = crypto::sealer::generate().rotate();
    for (const auto& k : keys.keys()) {
        println("{} {}", k.primary ? "primary" : "earlier", k.created.year() >= 2026);
    }
}
```

Output:

```text
primary true
earlier true
```

## See also

- [key_info](../sealer-key_info.md): what is listed of a key
- [retire](retire.md): a key taken out by its id
- [sgcl::crypto::sealer](README.md)
