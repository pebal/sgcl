[sgcl](../../README.md) › [crypto](../README.md) › [sealer](README.md)

# sgcl::crypto::sealer::retire

```cpp
sealer retire(uint32_t id) const;
```

Returns a new set without the key of `id`: what it sealed opens no more, refused as a wrong tag is. An id the set does
not hold gives a set of the same keys. The primary is never retired; [rotate](rotate.md) first. This set is left as
it is.

## Parameters

| Parameter | Description |
|---|---|
| `id` | the id of the key, from [keys](keys.md) |

## Return value

The new set.

## Complexity

Linear in the keys.

## Exceptions

- `invalid_argument` when `id` is the primary's.
- `logic_error` after [close](close.md).

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto keys = crypto::sealer::generate();
    auto old = keys.seal(string("before").as_span(), "notes");
    auto next = keys.rotate().retire(keys.keys()[0].id);
    println("{} {}", next.keys().size(), next.open(old, "notes").error().message());

    try {
        next.retire(next.keys()[0].id);
    } catch (const invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
1 sgcl::crypto::sealer::open: the data does not open (another key, purpose or data)
sgcl::crypto::sealer::retire: the primary key
```

## See also

- [rotate](rotate.md): a new primary
- [keys](keys.md): the ids
- [sgcl::crypto::sealer](README.md)
