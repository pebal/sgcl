[sgcl](../../README.md) › [encoding](../README.md) › [icalendar](README.md)

# sgcl::encoding::icalendar::properties, property_of, properties_of

```cpp
slice<const property> properties() const noexcept;                                   // (1)
optional<property> property_of(string_view name) const noexcept;                     // (2)
vector<property> properties_of(string_view name) const noexcept;                     // (3)
optional<property> property_of(std::same_as<std::nullptr_t> auto) const = delete;    // (4)
vector<property> properties_of(std::same_as<std::nullptr_t> auto) const = delete;    // (5)
```

1. The properties in order.
2. The first property of the name, in any case; `nullopt` when there is none.
3. Every property of the name, in order: ATTENDEE, EXDATE, CATEGORIES may be given several times.
- (4–5) Deleted: `nullptr` does not compile, which would otherwise reach the key's view: the keys are text, and a null
  pointer is none.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the property's name |

## Return value

- (1) The properties, a [slice](../../core/slice/README.md) of the buffer they lie in, nothing copied: they live as long
  as any slice of them, after the component is gone.
- (2) The first, or `nullopt`.
- (3) A vector of them.

## Complexity

- (1) Constant.
- (2–3) Linear in the properties.

## Exceptions

None.

## Notes

[add](add.md) of a property, [set](set.md) and [erase](erase.md) give a new component, whose properties lie in a
buffer of their own: a slice of the old component's keeps the old properties. The [add](add.md) of a component
shares the properties.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto calendar = encoding::icalendar::parse(
        "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//example//team//EN\r\n"
        "BEGIN:VEVENT\r\nUID:standup@example.com\r\nSUMMARY:Stand-up\\, daily\r\n"
        "DTSTART;TZID=Europe/Warsaw:20261005T093000\r\nRRULE:FREQ=WEEKLY;BYDAY=MO,TU,WE,TH,FR\r\n"
        "EXDATE;TZID=Europe/Warsaw:20261007T093000\r\nEND:VEVENT\r\n"
        "BEGIN:VTODO\r\nUID:report@example.com\r\nSUMMARY:Report\r\nDUE:20261009T170000Z\r\n"
        "END:VTODO\r\n"
        "END:VCALENDAR\r\n").value();
    auto event = calendar.components_of("VEVENT")[0];
    println(event.properties().size());
    println(event.property_of("DTSTART")->param("TZID", "?"));
    println(event.properties_of("ATTENDEE").size());
}
```

Output:

```text
5
Europe/Warsaw
0
```

## See also

- [text](text.md)
- [sgcl::encoding::icalendar](README.md)
