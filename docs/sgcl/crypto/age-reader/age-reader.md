[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [reader](README.md)

# sgcl::crypto::age::reader::reader

```cpp
reader() noexcept = default;                         // (1)
reader(const io::reader& in, const identity& id);    // (2)
reader(const reader& other) noexcept;                // (3), implicitly declared
reader(reader&& other) noexcept;                     // (4), implicitly declared
```

1. A reader that holds none: `!r`. `operator bool` and `==` work on it, and every other operation throws
   `std::logic_error` at the call, an async form before its task is made; it is given a reader by an assignment.
2. A reader of the file on `in` for `id`, which is cloned into the reader's state until the header is read; nothing
   is read until the first read. One managed state is made, and no buffer.
3. A handle of the same reader as `other`: one position, one error, shared.
4. The same; `other` keeps holding it, a move of the word being a copy.

A reader under a passphrase is made by [with_passphrase](with_passphrase.md).

## Parameters

| Parameter | Description |
|---|---|
| `in` | the stream the file comes from |
| `id` | the identity |
| `other` | the handle whose reader this one shares |

## Complexity

Constant.

## Exceptions

- (2) `std::invalid_argument` when `in` is an empty reader (default-constructed, or made of an empty stream or a
  null pointer); nothing is made.
- (1, 3–4) None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::age::reader none;
    println("{}", !none);

    auto id = crypto::age::identity::generate();
    io::buffer file(crypto::age::encrypt(string("abcdef").as_span(), id.to_recipient()));
    crypto::age::reader r(file, id);
    crypto::age::reader copy = r;
    vector<byte> three(3);
    auto n = r.read(three);
    println("{} {} {}", *n, string(three), copy.read_all_text().value());
}
```

Output:

```text
true
3 abc def
```

## See also

- [with_passphrase](with_passphrase.md): under a passphrase
- [read](read.md): the plaintext
- [operator==](operator_cmp.md): whether two handles share one reader
- [sgcl::crypto::age::reader](README.md)
