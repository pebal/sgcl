[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md) › [text](README.md)

# sgcl::mixin::text\<D, CharT, Traits\>::str

```cpp
std::basic_string<CharT, Traits> str() const;
```

Returns a `std::basic_string` with the same characters: for the interfaces that want one, and for building a new
string by appending. The characters are read as every member of the provider reads them: the class's
`as_string_view()`, else its own `as_slice()`, else the string its `as_string()` builds for the call.

## Parameters

None.

## Return value

A `std::basic_string<CharT, Traits>` holding a copy of the characters.

## Complexity

Linear in `size()`.

## Exceptions

What the class's `as_string()` throws, for a text built on each call; none for a string, a text slice and a class
whose characters are stable.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <string>

using namespace sgcl;

int main() {
    string s = "hello, world";
    std::string copy = s.str();
    copy += '!';
    println("{} {}", copy, s);
    println("{}", s.as_slice(7).str().size());
}
```

Output:

```text
hello, world! hello, world
5
```

## See also

- [as_string_view, operator view_type](as_string_view.md): the characters as a view, nothing copied
- [copy](copy.md): copies characters into an array
- [sgcl::mixin::text\<D, CharT, Traits\>](README.md)
