[sgcl](../../README.md) › [encoding](../README.md) › [pem](README.md)

# sgcl::encoding::pem::pem

```cpp
pem(const string& type, vector<byte> bytes);                                         // (1)
pem(const string& type, vector<byte> bytes, ordered_map<string, string> headers);    // (2)
explicit pem(string_view text);                                                      // (3)
template<size_t N>
explicit pem(const char (&text)[N]);                                                 // (4)
pem(std::nullptr_t) = delete;                                                        // (5)
pem(const pem& other);                                                               // (6)
pem(pem&& other) noexcept;                                                           // (7)
```

Constructs a block. There is no empty block to construct: a `pem` is made of its parts, or of a text, and only a
moved-from one is empty.

- (1–2) A block of the type, the bytes and, in (2), the headers in their order, each checked so that the block
  writes and reads back as it is: the type a label of RFC 7468 (printable ASCII but `-`, in words joined by one
  space or one hyphen, or nothing: `CERTIFICATE`, `X509 CRL`, `RSA PRIVATE KEY`), a header's name not empty,
  without a colon, white space or a control character, not starting with `-----`, a header's value without a
  control character (a tab inside it is fine) and without white space at either end, which a reader trims.
3. The first block of a text the program itself wrote — a test's key, a pinned certificate — as [parse](parse.md)
   reads it. A text from outside is parsed, and its error is a value; a literal of the program is constructed, and a
   wrong one is a mistake of the program, which throws. The text is given as a [string_view](../../core/aliases.md),
   which every text converts to: a string or a piece of one, a `std::string`, a `char*` or a `const char*` up to its
   NUL.
4. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first,
   so an array filled to the brim has no NUL and is not read past its end. The better match for an array than (3), so
   an array never decays to a pointer read to its NUL.
5. Deleted: `encoding::pem(nullptr)` does not compile, nor does `encoding::pem(0)`, which would otherwise reach the
   text's view.
6. A copy: the type's string shared, the bytes and the headers copied.
7. A move: the type, the bytes and the headers taken over, and the source left empty in all three, as a value is after
   a move: an empty type, no bytes, no headers, which [to_string](to_string.md) writes as `-----BEGIN -----` and
   `-----END -----`.

The copy and move assignments do what (6) and (7) do.

## Parameters

| Parameter | Description |
|---|---|
| `type` | the label, `"CERTIFICATE"` |
| `bytes` | the bytes, taken over |
| `headers` | the headers of RFC 1421, `Proc-Type`, `DEK-Info`, in their order, taken over |
| `text` | a text with a block |
| `other` | the block copied or moved from |

## Complexity

- (1–2) Linear in the length of the type and of the headers.
- (3–4) Linear in the length of the text.
- (6) Linear in the size of the bytes and of the headers.
- (7) Constant.

## Exceptions

- (1–2) `invalid_argument` when the type or a header is not one that reads back.
- (3–4) `bad_expected_access<encoding::error>` with `parse`'s error, its `what()` the error's message, when the text
  has no block or a malformed one.
- (6–7) None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::pem pinned("-----BEGIN CERTIFICATE-----\n"
                         "MIIBszCCAVmgAwIBAgIU\n"
                         "-----END CERTIFICATE-----\n");
    println("{} {}", pinned.type(), pinned.bytes().size());

    encoding::pem made("MESSAGE", vector<byte>(3));
    print("{}", made.to_string());
    encoding::pem taken(std::move(made));
    println("{} [{}] {}", taken.type(), made.type(), made.bytes().size());

    try {
        encoding::pem wrong("PRIVATE--KEY", vector<byte>(3));
    } catch (const invalid_argument& e) {
        println("{}", e.what());
    }
    try {
        encoding::pem cut("-----BEGIN CERTIFICATE-----\nMIIB\n");
    } catch (const bad_expected_access<encoding::error>& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
CERTIFICATE 15
-----BEGIN MESSAGE-----
AAAA
-----END MESSAGE-----
MESSAGE [] 0
sgcl::pem: a type that is not a label of RFC 7468
3:1: no END line for BEGIN CERTIFICATE
```

## See also

- [parse](parse.md): a block from a text from outside
- [to_string](to_string.md): the block as text
- [sgcl::encoding::pem](README.md)
