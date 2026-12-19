[sgcl](../../README.md) › [slog](../README.md) › [message](README.md)

# sgcl::slog::message::message

```cpp
template<class C>
requires std::same_as<C, const char*> || std::same_as<C, char*>
message(C text,                                                                           // (1)
        source_location where = source_location::current()) noexcept;
template<size_t N>
message(const char (&text)[N],                                                            // (2)
        source_location where = source_location::current()) noexcept;
template<class T>
requires std::is_convertible_v<const T&, string_view>
      && (!std::is_pointer_v<T>) && (!std::is_array_v<T>)
      && (!std::is_same_v<T, std::nullptr_t>)
message(const T& text,                                                                    // (3)
        source_location where = source_location::current()) noexcept(/* see below */);
```

Constructs a message that refers to `text`, at the place `where`. Not explicit: a verb's first argument converts.

1. A C string, to its first NUL; a null pointer is the empty text.
2. A literal or a character array, to its first NUL and never past its end.
3. Any other text that converts to a [string_view](../../core/aliases.md), read where it lies through that view: a
   [string](../../core/string/README.md) or a text slice, a `std::string`, a `std::string_view`. A text built per
   call, a document's node, gives its `.as_string()` at the call. `noexcept` when the conversion of `T` to a view
   does not throw, as for every text of the library.

- (1–3) `where` is, by default, the place the message is made: the call of the verb that takes it.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text of the record; referred to, not copied |
| `where` | the place of the call; the call itself by default |

## Complexity

- (1) Linear in the length of the text.
- (2) Linear in `N`.
- (3) Constant.

## Exceptions

- (1–2) None.
- (3) What the conversion of `text` to a `string_view` throws; none for the texts of the library, whose conversions
  do not throw.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/slog.h>

#include <string>

using namespace sgcl;

int main() {
    slog::logger log(io::stdout);
    const char* none = nullptr;
    char buffer[16] = "in a buffer";
    log.info(none, "n", 1);
    log.info(buffer);
    log.info(std::string("std::string"));
    slog::message m("made apart");
    println("{} {}", m.text(), m.where().line());
}
```

Output:

```text
time=2026-09-28T14:05:01.123+02:00 level=INFO msg="" n=1
time=2026-09-28T14:05:01.123+02:00 level=INFO msg="in a buffer"
time=2026-09-28T14:05:01.123+02:00 level=INFO msg=std::string
made apart 15
```

## See also

- [text](text.md), [where](where.md)
- [sgcl::slog::message](README.md)
