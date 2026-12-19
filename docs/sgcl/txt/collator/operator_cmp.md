[sgcl](../../README.md) › [txt](../README.md) › [collator](README.md)

# sgcl::txt::collator::operator==

```cpp
bool operator==(const collator& other) const noexcept;
```

Checks whether two collators put text in the same order: the same language's table, the same strength and the same
settings settled on. It is what a prepared searcher and a prepared text have to agree on before one can answer
about the other ([collated_text::find](../collated_text/find.md)). A copy shares what its collator was made with
and is equal to it at once; two collators made apart are compared by their settings, a few words, so two made with
the same settings are equal. `!=` is its negation.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the collator compared with this one |

## Return value

`true` when the two collators order every text alike, `false` otherwise.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::collator cs(txt::locale("cs"));
    println("{} {}", cs == txt::collator(txt::locale("cs-CZ")),
            cs == txt::collator(txt::locale("pl")));
    println("{}", cs != txt::collator(txt::locale("cs"), txt::strength::primary));
}
```

Output:

```text
true false
true
```

## See also

- [collated_searcher::by](../collated_searcher/by.md): the collator a pattern was weighed by
- [sgcl::txt::collator](README.md)
