[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::collation_type

```cpp
#include <sgcl/txt/collate.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    enum class collation_type : uint8_t {
        standard,
        pinyin,
        stroke,
        zhuyin,
        unihan,
    };
}
```

A collation of its own a language offers beside its default one: CLDR's `co` key, `-u-co-` in a BCP 47 tag. It is the
`type` of [collator::options](collator-options.md), the tag constructor of a [collator](collator/README.md) reads it
from `-u-co-` (`txt::collator("zh-u-co-stroke")`), and [collator::type](collator/type.md) says which one a collator
settled on. Chinese sorts by its reading in pinyin where it is written in simplified characters and by the number of
strokes where in traditional ones (`zh-TW`, `zh-HK`, `zh-MO`); Japanese and Korean have their standard collation and
the order of radicals and strokes. The tables are the optional headers of [sgcl/txt/collation/](collation.md): a type
whose header the program did not include falls back on the language's default where that header is included, and
on the root order where not.

| Value | Description |
|---|---|
| `standard` | every language's default collation; for Chinese, which has none of that name, its default type |
| `pinyin` | Chinese by the reading in pinyin, the default of `zh` (`collation/zh.h`) |
| `stroke` | Chinese by the number of strokes, the default of `zh-Hant` (`collation/zh-stroke.h`) |
| `zhuyin` | Chinese by the reading in Bopomofo (`collation/zh-zhuyin.h`) |
| `unihan` | the ideographs by radical and strokes, for Chinese, Japanese and Korean (`collation/unihan.h`) |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>
#include <sgcl/txt/collation/zh-stroke.h>
#include <sgcl/txt/collation/zh.h>

using namespace sgcl;

int main() {
    for (const char* tag : {"zh", "zh-TW", "zh-u-co-stroke", "zh-u-co-zhuyin", "ja"}) {
        txt::collator c(tag);
        println("{}: {}", tag, c.type() == txt::collation_type::pinyin   ? "pinyin"
                               : c.type() == txt::collation_type::stroke ? "stroke"
                                                                          : "standard");
    }
}
```

Output:

```text
zh: pinyin
zh-TW: stroke
zh-u-co-stroke: stroke
zh-u-co-zhuyin: pinyin
ja: standard
```

`zh-u-co-zhuyin` asks for a type whose header the program did not include, and gets the language's default.

## See also

- [collation](collation.md): the optional headers of the CJK collations
- [collator::options](collator-options.md), [collator::type](collator/type.md)
- [sgcl::txt](README.md)
