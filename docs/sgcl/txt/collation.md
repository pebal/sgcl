[sgcl](../README.md) › [txt](README.md)

# sgcl::txt collations of Chinese, Japanese and Korean

```cpp
#include <sgcl/txt/collation/zh.h>          // Chinese by pinyin: zh, zh-Hans, zh-CN, zh-SG
#include <sgcl/txt/collation/zh-stroke.h>   // by strokes: zh-Hant's default (zh-TW, zh-HK)
#include <sgcl/txt/collation/zh-zhuyin.h>   // by Bopomofo
#include <sgcl/txt/collation/unihan.h>      // radical and strokes: zh, ja, ko
#include <sgcl/txt/collation/ja.h>          // Japanese
#include <sgcl/txt/collation/ko.h>          // Korean
#include <sgcl/txt/collation/all.h>         // all six
```

The orders of Chinese, Japanese and Korean are optional headers (DESIGN 538): a [collator](collator/README.md) of
`zh`, `ja` or `ko` sorts by them once their header is included, and by the root order where it is not. Chinese
moves every ideograph — its pinyin order holds 45357 of them, its stroke order 98723 — so each order is a header
of its own and a program pays for the one it sorts by. A header holds its order as constant tables and registers it
when it is included, the way the [display names](names.md) do (below). Which order a collator sorts by is its
[collation type](collation_type.md): the language's default, or the one its options or its tag's `-u-co-` ask for.

What the orders do, from CLDR 46's rules:

| Header | Order |
|---|---|
| `zh.h` | the ideographs by their reading in pinyin, the Latin letters with their tone marks as accents (`mā` before `má`), the ideographs before Latin (`[reorder Hani]`) |
| `zh-stroke.h` | the ideographs by the number of their strokes, then Bopomofo, then Latin |
| `zh-zhuyin.h` | the ideographs by their reading in Bopomofo, the tone marks as accents |
| `unihan.h` | the ideographs by radical and strokes (CLDR's root data), with each language's other rules: Chinese's Latin, Japanese's kana, Korean's order of Hangul first |
| `ja.h` | Latin, then the kana, then the ideographs; the length mark ー as the vowel it lengthens (`かー` as `かあ`, a third level apart), the iteration marks as the kana they repeat, hiragana before katakana at the fourth level only (`かな` and `カナ` are one text at the default strength) |
| `ko.h` | Hangul before the ideographs, each hanja beside the syllable of its reading (`김` < `金` < `나`, a second level apart) |

The tables, as `tools/unicode_tables.py` prints them: 201.2 KB for Chinese by pinyin, 222.6 KB by strokes,
159.7 KB by zhuyin, 241.9 KB for the radical-stroke order, 75.3 KB for Japanese and 79.7 KB for Korean. An
ideograph's place in an order is one read of a two-stage table (its rank in the order), not a search: a comparison of two Chinese words costs what one of two
Latin words does.

## Rules

- Include a header in any translation unit: the order is then known to the whole program, for every collator made
  after the program starts. A collator made before main by a global's initializer may come before a header's
  registration.
- A collator of a locale whose header is not included sorts by the root order and says so: its
  [tailored](collator/tailored.md) is `false` and its [type](collator/type.md) `standard`.
- The orders are CLDR 46's, held to ICU 78, which carries CLDR 48: where the two releases read an ideograph
  differently, the test names it.
- `big5han` and `gb2312han` (the orders of the old character sets) and the `search` collations of Korean are not
  here.

## How it works

Including a header registers its orders: an inline variable of the header, initialized before `main`, puts a node in
the program's own memory on the library's list of orders, once a program; nothing is allocated, and nothing of the
program runs later. A collator looks for its order when it is made — the module's own tables by a bisection, then
the list — and keeps what it found, so a comparison never asks again. An ideograph of an order weighs one element,
its rank read from a two-stage table; a Korean hanja weighs as the jamo of its reading, three or four elements; an
ideograph that begins a rule of several (`重庆` in pinyin) is read as that rule. A letter the order weighs by the one
before it (Japanese `ー` after a kana) is read where both are in view; every other letter takes the root order's
path. The arrays of each header are an object of their own in the archive beside the library, `sgcl_tables`,
which linking `sgcl` links whether the library is static or shared
([Building and linking](../core/config.md#building-and-linking)): a program takes them, and runs the header's
registration, only when one of its files includes the header. On Windows a shared library still holds them all and
registers them at its load.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>
#include <sgcl/txt/collation/zh-stroke.h>
#include <sgcl/txt/collation/zh-zhuyin.h>
#include <sgcl/txt/collation/zh.h>
#include <algorithm>

using namespace sgcl;

int main() {
    vector<string> names = {"张伟", "王芳", "李娜", "刘洋", "陈静", "Anna"};
    for (auto tag : {"en", "zh", "zh-TW", "zh-u-co-zhuyin"}) {
        auto list = names;
        std::sort(list.begin(), list.end(), txt::collator(tag));
        print("{}:", tag);
        for (auto& name : list) {
            print(" {}", name);
        }
        println();
    }
}
```

Output:

```text
en: Anna 刘洋 张伟 李娜 王芳 陈静
zh: 陈静 李娜 刘洋 王芳 张伟 Anna
zh-TW: 王芳 刘洋 张伟 李娜 陈静 Anna
zh-u-co-zhuyin: 李娜 刘洋 张伟 陈静 王芳 Anna
```

The root puts the ideographs by code point; pinyin reads `chén lǐ liú wáng zhāng`; strokes count 4, 6, 7, 7, 7; and
Chinese puts the ideographs before Latin.

Japanese and Korean:

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>
#include <sgcl/txt/collation/ja.h>
#include <sgcl/txt/collation/ko.h>
#include <algorithm>

using namespace sgcl;

int main() {
    vector<string> japanese = {"佐藤", "さとう", "Sato", "サトー", "すずき"};
    vector<string> korean = {"김", "金", "이", "李", "박", "Kim", "朴"};
    std::sort(japanese.begin(), japanese.end(), txt::collator("ja"));
    std::sort(korean.begin(), korean.end(), txt::collator("ko"));
    auto show = [](const vector<string>& list) {
        for (auto& word : list) {
            print("{} ", word);
        }
        println();
    };
    show(japanese);
    show(korean);
}
```

Output:

```text
Sato さとう サトー すずき 佐藤 
김 金 李 박 朴 이 Kim 
```

## See also

- [collator](collator/README.md), [collation_type](collation_type.md)
- [display names](names.md): the other optional headers of the module
- [sgcl::txt](README.md)
