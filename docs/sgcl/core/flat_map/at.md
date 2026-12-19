[sgcl](../../README.md) › [core](../README.md) › [flat_map](README.md)

# sgcl::flat_map\<Key, T, Compare\>::at

```cpp
mapped_type& at(const key_type& key);                           // (1)
const mapped_type& at(const key_type& key) const;               // (2)
template<class K> mapped_type& at(const K& key);                // (3)
template<class K> const mapped_type& at(const K& key) const;    // (4)
```

Returns the value under `key`, which must be there.

- (3–4) Take part only when `Compare` declares `is_transparent`.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key of the element |

## Return value

A reference to the value under `key`.

## Complexity

Logarithmic in the size of the map.

## Exceptions

- `out_of_range` when the map does not hold `key`.
- (3–4) What the calls of `Compare` with a `K` throw.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_map<string, int> m = {{"a", 1}};
    m.at("a") += 10;
    println("{}", m.at("a"));
    try {
        m.at("b");
    } catch (const out_of_range&) {
        println("no b");
    }
}
```

Output:

```text
11
no b
```

## See also

- [operator[]](operator_at.md): the value under a key, inserted when absent
- [find](find.md): finds the element under a key
- [sgcl::flat_map\<Key, T, Compare\>](README.md)
