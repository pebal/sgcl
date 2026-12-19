[sgcl](../../README.md) › [txt](../README.md) › [locale](README.md)

# sgcl::txt::locale::calendar_keyword

```cpp
constexpr std::string_view calendar_keyword() const noexcept;
```

The calendar the tag asks for with BCP 47's `-u-ca-` key: `buddhist`, `japanese`, `islamic-umalqura`, one of the
keywords of CLDR's `bcp47/calendar.xml` (`buddhist chinese coptic dangi ethioaa ethiopic gregory hebrew indian islamic
islamic-civil islamic-rgsa islamic-tbla islamic-umalqura iso8601 japanese persian roc`), read in any case; empty where
the tag asks for none or for one that is not a keyword. [to_string](to_string.md) writes it back, and the time module
writes dates in it ([time::calendar_of](../../time/calendar_of.md)). The keyword is a part of the locale's value: two
locales that differ in it are not equal. [parent](parent.md), [maximize](maximize.md) and [minimize](minimize.md) do
not keep it.

## Parameters

None.

## Return value

The keyword, or an empty view.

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
    txt::locale l("ar-SA-u-ca-islamic-umalqura-nu-latn");
    println("{} {}", l.calendar_keyword(), l.to_string());
    println(txt::locale("th-TH").calendar_keyword().empty());
}
```

Output:

```text
islamic-umalqura ar-SA-u-ca-islamic-umalqura-nu-latn
true
```

## See also

- [latin_digits](latin_digits.md): the other key of `-u-` that is kept
- [sgcl::txt::locale](README.md)
