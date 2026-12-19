[sgcl](../../README.md) › [txt](../README.md) › [collator](README.md)

# sgcl::txt::collator::collator

```cpp
collator() noexcept;                                                                 // (1)
explicit collator(locale where, strength level = strength::tertiary) noexcept;       // (2)
explicit collator(strength level) noexcept;                                          // (3)
explicit collator(const options& how) noexcept;                                      // (4)
collator(locale where, const options& how) noexcept;                                 // (5)
explicit collator(string_view tag, strength level = strength::tertiary) noexcept;    // (6)
collator(string_view tag, const options& how) noexcept;                              // (7)
collator(std::nullptr_t, strength = strength::tertiary) = delete;                    // (8)
collator(std::nullptr_t, const options&) = delete;                                   // (9)
```

Constructs a collator of the root order or of a language's.

1. The root order, CLDR's, at tertiary strength, with no setting.
2. The order of the language of `where`, at the strength `level`, with the settings the language asks for.
3. The root order at the strength `level`.
4. The root order with the strength and the settings of `how`.
5. The order of the language of `where`, with the strength of `how`; each setting `how` gives overrules the
   language's, and each it leaves unset takes the language's.
6. (2) for the locale the tag `tag` names, given as a [string_view](../../core/aliases.md), which every text converts
   to, and read as [locale](../locale/README.md)`(tag)` reads it: `txt::collator("pl")`, a BCP-47 tag or a POSIX name
   (`pl-PL`, `pl_PL.UTF-8`); an unknown tag is the root order. The tag's `-u-co-` is read too, as `Intl.Collator` and
   ICU read it: `txt::collator("zh-u-co-stroke")` sorts Chinese by strokes ([collation_type](../collation_type.md));
   a keyword the module has no order for is the language's default.
7. (5) for the locale the tag `tag` names; the type of `how`, where it gives one, over the tag's `-u-co-`.

- (6–7) A constructor of its own rather than a locale made of a text by itself: every function that takes a locale
  would then take any text, and a misspelt tag would pass as the root locale without a word.
- (8–9) Deleted: `collator(nullptr)` and `collator(nullptr, how)` do not compile, nor do `collator(0)` and
  `collator(0, how)`, which would otherwise reach the tag's view.

What the language asks for is what the collator starts with, and what the caller writes is what it takes instead:
Danish sorts its capitals first and Thai shifts its punctuation aside; a caller who wants the Danish order with the
small letters first says so and the language is overruled, and one who says nothing gets the language's own answer
rather than silence. A language the library has no order for takes the root order ([tailored](tailored.md) says
which). The locale is read as CLDR reads it: its script and region where CLDR has an order of their own (`sr-Latn`,
`fr-CA`, `zh-Hant`), its language otherwise, and never the language of a script it is not usually written in
(`pa-Arab`). Chinese, Japanese and Korean take their orders from the headers of [collation](../collation.md) when
those are included, and the [collation type](../collation_type.md) settles which of a language's orders it is. Everything is settled here: whether anything given changes what an element weighs or how a weight is read,
and where nothing does, the comparison, the key and the walk that feeds them are those of the plain root order.

## Parameters

| Parameter | Description |
|---|---|
| `where` | the locale; its script and region count only where CLDR has an order of their own, so `locale("pl-PL")` is `locale("pl")` and `locale("zh-TW")` is `locale("zh-Hant")` |
| `tag` | the locale's tag, BCP-47 or POSIX, read as `locale(tag)` reads it, with its `-u-co-` |
| `level` | how much of a difference counts, a [strength](../strength.md) |
| `how` | the strength and the settings, [options](../collator-options.md) |

## Complexity

Constant: the likely subtags of the locale, and at most four bisections over the 105 locales of the tables
(and the few the headers of [collation](../collation.md) registered).

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::collator danish(txt::locale("da"));
    txt::collator own(txt::locale("da"), {.case_order = txt::case_order::lower_first});
    println("{} {}", danish.capitals_first(), own.capitals_first());
    println("{} {}", danish("A", "a"), own("A", "a"));
    println("{}", txt::collator(txt::locale("th")).shifts_punctuation());

    txt::collator polish("pl");
    bool same = txt::collator("pl_PL.UTF-8").where() == polish.where();
    println("{} {}", polish("lody", "łódź"), same);
}
```

Output:

```text
true false
true false
true
true true
```

## See also

- [options](../collator-options.md): the settings
- [tailored](tailored.md): whether the language has an order of its own
- [sgcl::txt::collator](README.md)
