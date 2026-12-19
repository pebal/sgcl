[sgcl](../../README.md) › [encoding](../README.md) › [vcard](README.md)

# sgcl::encoding::vcard::properties, property_of, properties_of

```cpp
slice<const property> properties() const noexcept;                                   // (1)
optional<property> property_of(string_view name) const noexcept;                     // (2)
vector<property> properties_of(string_view name) const noexcept;                     // (3)
optional<property> property_of(std::same_as<std::nullptr_t> auto) const = delete;    // (4)
vector<property> properties_of(std::same_as<std::nullptr_t> auto) const = delete;    // (5)
```

1. The properties in order.
2. The first property of the name, in any case; `nullopt` when there is none.
3. Every property of the name, in order: EMAIL, TEL, ADR are often given several times.
- (4–5) Deleted: `nullptr` does not compile, which would otherwise reach the key's view: the keys are text, and a null
  pointer is none.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the property's name |

## Return value

- (1) The properties, a [slice](../../core/slice/README.md) of the buffer they lie in, nothing copied: they live as long
  as any slice of them, after the card is gone.
- (2) The first, or `nullopt`.
- (3) A vector of them.

## Complexity

- (1) Constant.
- (2–3) Linear in the properties.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto card = encoding::vcard::parse(
        "BEGIN:VCARD\r\nVERSION:4.0\r\nFN:Jan Kowalski\r\nN:Kowalski;Jan;;;\r\n"
        "EMAIL;TYPE=work:jan@example.com\r\nEMAIL;TYPE=home:jan@home.example\r\n"
        "TEL;VALUE=uri;TYPE=cell:tel:+48-600-000-000\r\nORG:Example\\, Inc.\r\n"
        "END:VCARD\r\n").value();
    println(card.properties().size());
    println(card.property_of("N")->components());
    println(card.properties_of("email").size());
}
```

Output:

```text
7
["Kowalski", "Jan", "", "", ""]
2
```

## See also

- [text](text.md)
- [sgcl::encoding::vcard](README.md)
