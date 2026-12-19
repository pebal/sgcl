[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::has_dictionary

```cpp
#include <sgcl/txt/segment.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    bool has_dictionary(script s) noexcept;
}
```

Returns whether the words of the script `s` are found with a dictionary in this program: Thai, Lao, Khmer and
Myanmar (Burmese), and Han, Hiragana and Katakana, whose words one dictionary of Chinese and Japanese holds. A
dictionary is in the program once its header of [sgcl/txt/dictionaries/](dictionaries.md) is included. Without it the
rules of UAX #29 and #14 alone cut the text: [word_breaks](word_breaks/README.md) cuts a run of Thai, Lao, Khmer or
Burmese between every letter and [line_breaks](line_breaks/README.md) does not cut it at all; Chinese and Japanese
words are each ideograph and each kana (a run of katakana held together), and their lines break between any two
with a dictionary or without.

## Parameters

| Parameter | Description |
|---|---|
| `s` | the script |

## Return value

`true` when a dictionary of the script is in the program; `false` for a script no dictionary is for (Latin, Hangul).

## Complexity

Constant: one load.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    string text = "ภาษาไทย";
    println("{}", txt::has_dictionary(txt::script::thai));
    println("{} words", txt::words(text).count());
}
```

Output:

```text
false
7 words
```

No dictionary is included here, so every letter of the Thai is a word.

## See also

- [dictionaries](dictionaries.md): the optional headers
- [script](script.md)
- [sgcl::txt](README.md)
