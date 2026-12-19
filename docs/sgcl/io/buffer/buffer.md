[sgcl](../../README.md) › [io](../README.md) › [buffer](README.md)

# sgcl::io::buffer::buffer

```cpp
buffer() noexcept;                                     // (1)
buffer(const buffer&) noexcept = default;              // (2)
buffer(buffer&&) noexcept = default;                   // (3)
explicit buffer(span<const byte> initial) noexcept;    // (4)
explicit buffer(string_view initial) noexcept;         // (5)
template<size_t N>
explicit buffer(const char (&initial)[N]) noexcept;    // (6)
buffer(std::nullptr_t) = delete;                       // (7)
```

Constructs a buffer. Every constructor but the copy and the move makes the state at once, so that a copy made
later always shares it.

1. An empty buffer, its state made.
2. The same buffer as the other handle: the word copied, the bytes shared.
3. The same, the word moved: a move of a tracked word is a copy, so the handle moved from is still the same buffer.
4. A buffer holding a copy of the bytes of `initial`, from any contiguous memory: an array on the stack, a
   `std::vector<byte>`, a `vector<byte>`, a slice.
5. A buffer holding a copy of the characters of `initial`, given as a [string_view](../../core/aliases.md), which
   every text converts to: a string or a piece of one, a `std::string`, a `std::string_view`, a `char*` or a
   `const char*` up to its NUL. The text is read, not kept.
6. A buffer holding a copy of a literal or an array of `char`: its characters up to its first NUL or its end,
   whichever comes first, so an array filled to the brim has no NUL and is not read past its end. The better match
   for an array than (5), so an array never decays to a pointer read to its NUL.
7. Deleted: `io::buffer(nullptr)` does not compile, nor does `io::buffer(0)`, which would otherwise reach the text's
   view through a null pointer.

The write position of (4)–(6) is at the end: a write appends.

## Parameters

| Parameter | Description |
|---|---|
| `initial` | the bytes or the text the buffer starts with |

The copy and the move (2–3) take the other handle, unnamed.

## Complexity

- (1)–(3) Constant.
- (4)–(6) Linear in the size of `initial`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer empty;
    io::buffer from_text("text");
    io::buffer from_bytes(vector<byte>{byte('b'), byte('y')});
    io::buffer from_view(std::string_view("a view"));
    char brim[3] = {'a', 'b', 'c'};  // no NUL: read to the end of the array
    io::buffer from_array(brim);
    io::buffer same = from_text;
    same.write("!");
    println("{} [{}] [{}]", empty.size(), from_text.text(), from_bytes.text());
    println("[{}] [{}] {}", from_view.text(), from_array.text(), from_array.size());
}
```

Output:

```text
0 [text!] [by]
[a view] [abc] 3
```

## See also

- [operator=](operator_assign.md)
- [release](release.md): the bytes out of a buffer
- [sgcl::io::buffer](README.md)
