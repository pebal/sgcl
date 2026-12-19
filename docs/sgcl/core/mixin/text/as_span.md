[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md) › [text](README.md)

# sgcl::mixin::text\<D, CharT, Traits\>::as_span

```cpp
span<const byte> as_span() const noexcept;
```

Returns the bytes of the characters as a [span](../../aliases.md)`<const byte>`, the standard's `std::span` under
the library's name: `size() * sizeof(CharT)` bytes at `data()`, nothing copied. It is the `as_span()` of
[family::bytes](../../family/bytes.md), which every text lists by implication: a text's bytes are its characters'.
It exists only over stable characters — a class with `as_string_view()`, or with an `as_slice()` of its own
(a string, a text slice, a class that keeps a piece of a string) — since the span must outlive the call; a text
built on each call (`as_string()` alone) has no `as_span()` and is no member of `family::bytes`.

## Parameters

None.

## Return value

A span of the bytes of the characters.

## Complexity

Constant.

## Exceptions

None.

## Notes

The span holds nothing: it is valid while the object, or what holds its characters, lives, and is never a field
or a capture of a deferred call. What is kept past the call is a `slice<const byte>` made of the object
([slice](../../slice/slice.md)), with the owner the object's characters have.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// Reads the bytes of any member of family::bytes: a string, a text slice, a
// vector of bytes, a class of the program with stable characters
size_t count_high(const req::declares<family::bytes> auto& b) {
    size_t n = 0;
    for (byte x : b.as_span()) {
        n += x >= byte{0x80};
    }
    return n;
}

// Characters in a buffer of the object's own: stable, so the provider gives
// as_span() and the class is bytes
class name
: public mixin::text<name> {
public:
    using families = sgcl::families<family::text>;

    explicit name(string_view s) { s.copy(_chars, sizeof _chars - 1); }
    string_view as_string_view() const noexcept { return _chars; }

private:
    char _chars[16] = {};
};

int main() {
    string s = "żółw";
    name host("żółw");
    println("{} {} {}", s.as_span().size(), count_high(s), count_high(s.as_slice(2)));
    println("{} {} {}", host.as_span().size(), count_high(host), req::declares<name, family::bytes>);
}
```

Output:

```text
7 6 4
7 6 true
```

## See also

- [as_string_view, operator view_type](as_string_view.md): the characters as a view, over the same stable characters
- [slice: as_span](../../slice/as_span.md): a slice's own; [family::bytes](../../family/bytes.md): the contract
- [sgcl::mixin::text\<D, CharT, Traits\>](README.md)
