[sgcl](../README.md) › [time](README.md)

# sgcl::time message_dates

```cpp
#include <sgcl/time/message_dates.h>   // not part of <sgcl/time.h>
```

The date and time arguments of [txt::message_format](../txt/message_format/README.md) — `{d, date, long}`,
`{t, time, short}`, `{d, date, ::yMMMd}` — written as the locale writes dates, by the [localized](date_format/README.md)
formatting of this module: a program that includes this header, in any one of its files, has them; without it a date
argument is written as the value's text. The value is milliseconds since 1970, in UTC, or RFC 3339 text with its
offset.

The header declares nothing: including it registers the time module with txt, which does not depend on time. The
registration is why it is a header of its own: it reaches the whole of the localized formatting and its CLDR data,
about a megabyte of patterns, names and calendars, which a program linked statically that includes only `sgcl/time.h`
does not carry (a shared library holds every module whatever the program includes).

## Rules

- Nothing tells a program that lacks the header: it compiles and runs, and a date or time argument comes out as the
  value given — the example below without its second line prints `Termin: 2026-12-24T18:00:00+01:00.` A message
  is text read at run time, often from a catalog of translations, so the compiler cannot see that it holds a date.
- Include the header in any translation unit: the arguments are then written so in the whole program. A message
  written before main by a global's initializer may come before the header's registration.
- A program that writes dates itself, through [date_format](date_format/README.md) or [to_string](to_string.md) with
  a locale, does not need it; only the arguments of `txt::message_format` do.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/time/message_dates.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::message_format m("Termin: {d, date, long}.", txt::locale("pl"));
    println("{}", m.format(txt::object{{"d", "2026-12-24T18:00:00+01:00"}}));
}
```

Output:

```text
Termin: 24 grudnia 2026.
```

## See also

- [txt::message_format](../txt/message_format/README.md)
- [txt::message_format::format](../txt/message_format/format.md)
- [date_format](date_format/README.md)
- [tzdata.h](tzdata.md): the other optional header
- [sgcl::time](README.md)
