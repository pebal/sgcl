[sgcl](../../README.md) › [encoding](../README.md) › [json](../json/README.md) › [writer](README.md)

# sgcl::encoding::json::writer::value

```cpp
const writer& value(std::nullptr_t) const;                            // (1)
const writer& value(const char* text) const;                          // (2)
template<class T> const writer& value(const T& v) const;              // (3)
template<class V, class T>
const writer& value(const V& v, const mapper_view<T>& view) const;    // (4)
```

Writes a value: an element of the array open, the value of the member whose [key](key.md) came last, or a value
at the top level, which a line ending follows. A value where a key belongs (directly inside an object) is a
mistake, kept and reported by [flush](flush.md). The text is written as [to_string](../json/to_string.md) writes
a json.

1. `null`.
2. A C string, to its first NUL, as a JSON string with the escapes it needs.
3. A value of one of the types a json is made of — a [json](../json/README.md) as it is, a `bool`, an integer of any type
   but `bool` and the characters (exactly, `uint64_t` and `int64_t` whole), a `float`, a `double` or a
   `long double` (a `float` with its own shortest digits, a `long double` as a `double`), a
   [string](../../core/string/README.md), a `string_slice`, a `std::string` or a `string_view`
   (`std::string_view`) — or a value of
   any other type a field may have, written by its fields as [json::stringify](../json/stringify.md) writes it
   ([field_list](../../core/field_list/README.md)): a type with `describe`, a container, a map (a hash map with its keys sorted
   unless [style](../json-style.md)`::sort_keys` is `false`), an optional. NaN or an infinity is a mistake, and
   so is a value of a type of the program that has no text — an enum's value past its names, a cycle of pointers
   past 512 levels — reported with its path inside the value.
4. A value through a [view](../../core/mapper_view/README.md) of `T`, as
   [json::stringify](../json/stringify.md)`(v, view)` writes it: every `T` it reaches by the view's entries.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the characters of a string |
| `v` | the value |
| `view` | the view the `T`s are written through |

## Return value

`*this`, for the next step in the chain.

## Complexity

Linear in the length of the value's text.

## Exceptions

- (1–4) `std::logic_error` when the handle is empty (default-constructed).
- (3) For a type of the program, what its `describe`, a field's `to_text` or `to_json` throw; nothing more for the
  types a json is made of.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

#include <cmath>

using namespace sgcl;

struct point {
    double x = 0;
    double y = 0;

    void describe(field_list& f) {
        f.add("x", x);
        f.add("y", y);
    }
};

int main() {
    encoding::json::writer out(io::stdout);
    out.begin_array().value(nullptr).value("tab\t").value(true);
    out.value(UINT64_MAX).value(0.1f).value(1e21);
    out.value(encoding::json::parse(R"({"raw": [1]})").value()).end_array();
    out.value(vector<point>{{1, 2}, {3, 4.5}});
    out.value(map<string, int>{{"b", 2}, {"a", 1}});
    out.flush();

    encoding::json::writer wrong(io::stdout);
    wrong.value(vector<point>{{1, 2}, {std::nan(""), 0}});
    println(wrong.flush().error().message());
}
```

Output:

```text
[null,"tab\t",true,18446744073709551615,0.1,1e+21,{"raw":[1]}]
[{"x":1,"y":2},{"x":3,"y":4.5}]
{"a":1,"b":2}
json: /1/x: NaN is not a JSON number: unsupported value
```

## See also

- [key](key.md): the key of a member
- [json::stringify](../json/stringify.md): a value whole, into a string
- [field_list](../../core/field_list/README.md): how a type of the program is written
- [sgcl::encoding::json::writer](README.md)
