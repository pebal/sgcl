[sgcl](../../README.md) › [encoding](../README.md) › [mime](README.md)

# sgcl::encoding::mime::mime

```cpp
mime() noexcept;                         // (1)
explicit mime(string_view text);         // (2)
template<size_t N>
explicit mime(const char (&text)[N]);    // (3)
mime(std::nullptr_t) = delete;           // (4)
```

1. No type: [empty](empty.md) is `true` and [to_string](to_string.md) is `""`.
2. The type [parse](parse.md) reads of the text: for a text the program itself writes, a literal; one from outside is
   parsed. The text is given as a [string_view](../../core/aliases.md), which every text converts to: a string or a
   piece of one, a `std::string`, a `char*` or a `const char*` up to its NUL.
3. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first,
   so an array filled to the brim has no NUL and is not read past its end. The better match for an array than (2), so
   an array never decays to a pointer read to its NUL.
4. Deleted: `encoding::mime(nullptr)` does not compile, nor does `encoding::mime(0)`, which would otherwise reach the
   text's view.

The copy and the move are the implicit ones and copy the handle.

## Parameters

| Parameter | Description |
|---|---|
| `text` | a media type, `type/subtype` and its parameters |

## Complexity

Linear in the size of the text.

## Exceptions

- (2–3) [bad_expected_access](../../core/bad_expected_access/README.md)`<encoding::error>` when the text is not a media
  type.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::mime none;
    encoding::mime json("application/json; charset=utf-8");
    println("{} [{}] {}", none.empty(), none.to_string(), json.essence());
}
```

Output:

```text
true [] application/json
```

## See also

- [parse](parse.md)
- [sgcl::encoding::mime](README.md)
