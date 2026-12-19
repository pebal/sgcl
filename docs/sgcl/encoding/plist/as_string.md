[sgcl](../../README.md) › [encoding](../README.md) › [plist](README.md)

# sgcl::encoding::plist::as_string, as_date, as_data, as_uid

```cpp
string as_string() const;                                // (1)
optional<time::datetime> as_date() const noexcept;       // (2)
optional<slice<const byte>> as_data() const noexcept;    // (3)
optional<uint64_t> as_uid() const noexcept;              // (4)
```

1. The text of the value whatever its kind, as the XML form writes it — the text a plist is as a member of
   [sgcl::family::text](../../core/family/text.md): a string's characters; an integer in decimal; a real in its
   shortest form with a point (`2.0`, `1.5`); `true` or `false`; a date in ISO 8601 in UTC
   (`2024-01-02T03:04:05Z`); data in base64; a UID in decimal; a dictionary or an array its document,
   [to_xml](to_xml.md).
2. A date, in UTC; `nullopt` for a value of another kind.
3. Data; the slice keeps it alive; `nullopt` for a value of another kind.
4. A UID; `nullopt` for a value of another kind.

Whether the value is a string is [is_string](../mixin/document_ops/is_string.md); a read that takes a string
alone, with a fallback for every other kind, asks it first: `name.is_string() ? name.as_string() : fallback`. The
numbers and booleans are the conversions of [mixin::document_ops](../mixin/document_ops/README.md),
`p["port"].as_int(80)`. They read a string's characters as a number of the XML form: an integer in decimal or `0x`
with its sign, a real, `nan`, `inf` — `as_int()` of the string `"-0x10"` is -16, of a date `nullopt`.

## Parameters

None.

## Return value

- (1) The text of the value.
- (2–4) The value, or `nullopt`.

## Complexity

- (1) Constant for a string; linear in the size of the value for a dictionary, an array and data.
- (2–4) Constant.

## Exceptions

- (1) `invalid_argument` where [to_xml](to_xml.md) of a dictionary or an array throws it; `length_error` when the
  text would pass a string's size. The value is unchanged.
- (2–4) None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::plist p = encoding::plist::array({"0x10", int64_t(-5), 2.0, true,
        encoding::plist::data(vector<byte>{byte(1), byte(2)}), encoding::plist::uid(7)});
    for (auto& v : p.elements()) {
        println("{} {} {}", v.as_string(), v.is_string(), v.as_int(-1));
    }
    println(p[5].as_uid().value());
}
```

Output:

```text
0x10 true 16
-5 false -5
2.0 false 2
true false 1
AQI= false -1
7 false -1
7
```

## See also

- [type](type.md): the kind of the value
- [to_xml](to_xml.md): the document
- [as_int](../mixin/document_ops/as_int.md): a string's number, where it is one
- [sgcl::encoding::plist](README.md)
