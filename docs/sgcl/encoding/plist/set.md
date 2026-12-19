[sgcl](../../README.md) › [encoding](../README.md) › [plist](README.md)

# sgcl::encoding::plist::set, erase, push_back

```cpp
plist set(const string& key, const plist& value) const noexcept;    // (1)
plist erase(string_view key) const noexcept;                        // (2)
plist push_back(const plist& value) const noexcept;                 // (3)
plist erase(std::same_as<std::nullptr_t> auto) const = delete;      // (4)
```

New values; this one never changes.

1. A dictionary with the key set: its value replaced in its place, or the member added at the end. Of another kind, a
   dictionary of the one member.
2. The dictionary without the key; another kind as it is.
3. An array with the value added at the end. Of another kind, an array of the one element.
4. Deleted: `nullptr` does not compile, which would otherwise reach the key's view: the keys are text, and a null
   pointer is none.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key |
| `value` | the value |

## Return value

The new value.

## Complexity

Linear in the members or the elements.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto p = encoding::plist::dictionary({{"a", 1}});
    auto q = p.set("b", 2).set("a", 3).erase("b");
    println("{} {} {}", p["a"].as_int(), q["a"].as_int(), q.size());
}
```

Output:

```text
1 3 1
```

## See also

- [array, dictionary](array.md)
- [sgcl::encoding::plist](README.md)
