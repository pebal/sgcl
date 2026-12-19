[sgcl](../../README.md) › [time](../README.md) › [interval](README.md)

# sgcl::time::interval::to_string, sgcl::time::operator\<\< (sgcl::time::interval)

```cpp
string to_string() const noexcept;                                                             // (1)
template<class CharT, class Traits>
friend std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os,    // (2)
                                                     const interval& i);
```

1. `start/end`, each instant as [datetime::to_string](../datetime/to_string.md) writes it: RFC 3339, in its own zone's offset, with the fraction of a second where there is one. An interval made from a period is written with the instants the period led to.
2. Writes `i.to_string()` to a stream.

## Parameters

| Parameter | Description |
|---|---|
| `os` | the stream |
| `i` | the interval |

## Return value

- (1) The text.
- (2) `os`.

## Complexity

Constant.

## Exceptions

- (1) None.
- (2) What the stream throws.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    time::zone warsaw("Europe/Warsaw");
    time::interval i(time::date(2026, 10, 24).at(20, 0, warsaw), time::period(0, 0, 1));
    println(i);
}
```

Output:

```text
2026-10-24T20:00:00+02:00/2026-10-25T20:00:00+01:00
```

## See also

- [parse](parse.md): the text read
- [sgcl::time::interval](README.md)
