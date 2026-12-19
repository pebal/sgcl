[sgcl](../../README.md) › [encoding](../README.md) › [icalendar](README.md)

# sgcl::encoding::icalendar::icalendar

```cpp
icalendar() noexcept;                                  // (1)
explicit icalendar(string_view name) noexcept;         // (2)
template<size_t N>
explicit icalendar(const char (&name)[N]) noexcept;    // (3)
icalendar(std::nullptr_t) = delete;                    // (4)
```

1. A VCALENDAR of `VERSION:2.0` and `PRODID:-//sgcl//sgcl//EN`, nothing else: the start of a calendar a program
   writes.
2. An empty component of the name, upper-cased: `icalendar("VEVENT")`. The name is given as a
   [string_view](../../core/aliases.md), which every text converts to: a string or a piece of one, a `std::string`, a
   `char*` or a `const char*` up to its NUL.
3. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first,
   so an array filled to the brim has no NUL and is not read past its end. The better match for an array than (2), so
   an array never decays to a pointer read to its NUL.
4. Deleted: `encoding::icalendar(nullptr)` does not compile, nor does `encoding::icalendar(0)`, which would otherwise
   reach the name's view.

The copy and the move are the implicit ones and copy the handle.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the component's name |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::icalendar calendar = encoding::icalendar().add(
        encoding::icalendar("VEVENT")
            .add(encoding::content_line("UID", "lunch@example.com"))
            .add(encoding::content_line::text("SUMMARY", "Lunch, with the team"))
            .add(encoding::content_line("DTSTART", {{"TZID", {"Europe/Warsaw"}}}, "20261006T120000")));
    print(calendar.to_string());
}
```

Output:

```text
BEGIN:VCALENDAR
VERSION:2.0
PRODID:-//sgcl//sgcl//EN
BEGIN:VEVENT
UID:lunch@example.com
SUMMARY:Lunch\, with the team
DTSTART;TZID=Europe/Warsaw:20261006T120000
END:VEVENT
END:VCALENDAR
```

## See also

- [add](add.md)
- [sgcl::encoding::icalendar](README.md)
