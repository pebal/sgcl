[sgcl](../../README.md) › [encoding](../README.md) › [plist](README.md)

# sgcl::encoding::plist::operator[], contains

```cpp
plist operator[](string_view key) const noexcept;                   // (1)
plist operator[](size_t index) const noexcept;                      // (2)
template<class N>
requires std::same_as<N, std::nullptr_t>
plist operator[](N) const = delete;                                 // (3)
bool contains(string_view key) const noexcept;                      // (4)
bool contains(std::same_as<std::nullptr_t> auto) const = delete;    // (5)
```

1. A dictionary's value of the key.
2. An array's element at the index; a literal `0` is the index.
3. Deleted: `p[nullptr]` does not compile, which would otherwise reach the key's view: the keys are text, and a null
   pointer is none.
4. Whether a dictionary has the key.
5. Deleted: `nullptr` does not compile, which would otherwise reach the key's view: the keys are text, and a null
   pointer is none.

For a value of another kind, or what is not there, (1–2) give an empty dictionary and (4) `false`.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key |
| `index` | the index |

## Return value

The value; whether the key is there.

## Complexity

Linear in the members; (2) constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto p = encoding::plist::dictionary({{"list", encoding::plist::array({10, 20})}});
    println("{} {} {}", p["list"][1].as_int(), p.contains("list"), p["none"].size());
}
```

Output:

```text
20 true 0
```

## See also

- [size, elements, members](size.md)
- [sgcl::encoding::plist](README.md)
