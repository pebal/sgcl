[sgcl](../../README.md) › [txt](../README.md) › [collator](README.md)

# sgcl::txt::collator::type

```cpp
collation_type type() const noexcept;
```

Returns the [collation type](../collation_type.md) the collator settled on: the one asked for (the `type` of its
[options](../collator-options.md), else the `-u-co-` of its tag) where its table is in the program, else the
language's default — `pinyin` for `zh`, `stroke` for `zh-Hant` and the locales whose likely script it is (`zh-TW`,
`zh-HK`, `zh-MO`), `standard` for every other language — where that table is, else `standard`, the root order. It is
the same rule ICU follows for a type it does not have.

## Parameters

None.

## Return value

The collation type the collator sorts by.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>
#include <sgcl/txt/collation/ko.h>

using namespace sgcl;

int main() {
    txt::collator korean("ko");
    txt::collator chinese("zh");  // collation/zh.h is not included here
    println("{} {}", korean.tailored(), korean.type() == txt::collation_type::standard);
    println("{} {}", chinese.tailored(), chinese.type() == txt::collation_type::standard);
}
```

Output:

```text
true true
false true
```

## See also

- [tailored](tailored.md): whether the library has an order of its own for the locale
- [collation_type](../collation_type.md), [collation](../collation.md)
- [sgcl::txt::collator](README.md)
