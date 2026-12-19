[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [writer](README.md)

# sgcl::crypto::age::writer::writer

```cpp
writer() noexcept = default;                                   // (1)
writer(const io::writer& out, const recipient& to);            // (2)
writer(const io::writer& out, const vector<recipient>& to);    // (3)
writer(const writer& other) noexcept;                          // (4), implicitly declared
writer(writer&& other) noexcept;                               // (5), implicitly declared
```

1. A writer that holds none: `!w`. `operator bool` and `==` work on it, and every other operation throws
   `std::logic_error` at the call, an async form before its task is made; it is given a writer by an assignment.
2. A writer into `out` of a file to `to`: the file key, the stanza and the header made now, written with the first
   write or the close. The file key is zeroed before the constructor returns; the payload key stays in the writer's
   state until [close](close.md) or the first error of the stream under it.
3. The same to every recipient of `to`.
4. A handle of the same writer as `other`: one stream, one sealer, shared.
5. The same; `other` keeps holding it, a move of the word being a copy.

A writer under a passphrase is made by [with_passphrase](with_passphrase.md).

## Parameters

| Parameter | Description |
|---|---|
| `out` | the stream the file goes to |
| `to` | the recipient, or the recipients |
| `other` | the handle whose writer this one shares |

## Complexity

- (1, 4–5) Constant.
- (2–3) A stanza a recipient.

## Exceptions

- (2–3) `std::invalid_argument` when `out` is an empty writer (default-constructed, or made of an empty stream or a
  null pointer); nothing is made.
- (3) `invalid_argument` when `to` is empty, or holds so many recipients that the header would pass a mebibyte, the
  most a [reader](../age-reader/README.md) reads.
- (1, 4–5) None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::age::writer none;
    println("{}", !none);

    auto id = crypto::age::identity::generate();
    io::buffer file;
    crypto::age::writer w(file, id.to_recipient());
    crypto::age::writer copy = w;
    w.write("hello, ");
    copy.write("world");
    if (auto done = copy.close(); !done) println("{}", done.error().message());
    println("{} {}", file.size(), string(crypto::age::decrypt(file.data(), id).value()));
}
```

Output:

```text
true
212 hello, world
```

## See also

- [with_passphrase](with_passphrase.md): under a passphrase
- [close](close.md): the end of the file
- [operator==](operator_cmp.md): whether two handles share one writer
- [sgcl::crypto::age::writer](README.md)
