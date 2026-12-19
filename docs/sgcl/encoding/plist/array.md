[sgcl](../../README.md) › [encoding](../README.md) › [plist](README.md)

# sgcl::encoding::plist::array, dictionary

```cpp
static plist array(std::initializer_list<plist> elements) noexcept;         // (1)
static plist array(const vector<plist>& elements) noexcept;                 // (2)
static plist dictionary(std::initializer_list<member> members) noexcept;    // (3)
static plist dictionary(const vector<member>& members) noexcept;            // (4)
```

- (1–2) An array of the elements, in order.
- (3–4) A dictionary of the members, in order; a key given twice keeps its first place and its last value.

## Parameters

| Parameter | Description |
|---|---|
| `elements` | the values |
| `members` | the keys and their values |

## Return value

The value.

## Complexity

Linear in the elements; (3–4) quadratic in the members.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto p = encoding::plist::dictionary({{"list", encoding::plist::array({1, "two", 3.5})}, {"list", false}});
    println("{} {}", p.size(), int(p["list"].type()));
}
```

Output:

```text
1 5
```

## See also

- [set, erase, push_back](set.md)
- [sgcl::encoding::plist](README.md)
