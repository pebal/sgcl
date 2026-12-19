[sgcl](../../README.md) › [office](../README.md)

# sgcl::office::error

```cpp
#include <sgcl/office/error.h>   // or <sgcl/office.h>

namespace sgcl::office {
    class error {
    public:
        using families = sgcl::families<sgcl::family::error>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::office::error` is what went wrong in a workbook, an Avro container file or an Arrow IPC file or stream: the
[reason](../error-reason.md), where — the part of the package (`"xl/worksheets/sheet2.xml"`, `"content.xml"`), the
block or the message — and the cell (`"B17"`) when the error is a cell's, and the words. It is the error of every
format of the module: every function that reads or writes one returns an
[expected](../../core/expected/README.md)`<T, office::error>`, and a reading that goes on (the rows of a sheet, the
records of a container, the batches of a stream) gives it as its last element.

## Rules

- Declares [family::error](../../core/family/error.md), the family of the library's errors: a function over any of them,
  `const req::declares<family::error> auto&`, takes it, and the text they share is the error's own
  [message](message.md).
- A value: copied, compared, held in an `expected`.
- Nothing the module reads throws: data the format does not allow is `corrupt`, data it allows and the module does
  not read `unsupported`, more than the options allow `limit_exceeded`. What throws is a mistake of the caller's own
  (an index past the end, a column of another type), as a container's `at` does.
- An error of the [encoding](../../encoding/README.md) underneath (an Avro datum, the XML of a part) comes with its
  words, and its place in the part when it has one.
- Text from the file in the part, the cell or the words goes into the [message](message.md) escaped: valid UTF-8
  kept, controls and bytes that are not UTF-8 written as `\xHH`; [part](part.md) and [cell](cell.md) give it as found.
- A default-constructed error has no reason (`reason{}`, which names no value of the enumeration) and the message
  `"no error"`.

## Member types

| Type | Definition |
|---|---|
| [reason](../error-reason.md) | why: `io`, `not_recognized`, `corrupt`, `unsupported`, `limit_exceeded`, `unsupported_encryption`, `type_mismatch`, `invalid_argument`, `password_required`, `wrong_password` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](error.md) | an error of a reason, a place and words |

#### Observers

| Function | Description |
|---|---|
| [why](why.md) | the [reason](../error-reason.md) |
| [part](part.md) | the part of the package, the block or the message; empty when none |
| [cell](cell.md) | `"B17"` when the error is a cell's; empty otherwise |
| [message](message.md) | the whole of it as a sentence: `"xl/worksheets/sheet1.xml B2: ..."` |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | the same reason, place and words |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    io::buffer text("name,count\npen,3\n");
    auto book = office::workbook::from_bytes(text.data());
    println(book.error().why() == office::error::reason::not_recognized);
    println(book.error().message());
    auto missing = office::workbook::open("missing.xlsx");
    println(missing.error().message());
}
```

Output:

```text
true
offset 0: zip: not a zip file
open missing.xlsx: No such file or directory
```

## See also

- [error::reason](../error-reason.md)
- [compress::error](../../compress/error/README.md), [encoding::error](../../encoding/error/README.md): the errors of the
  modules underneath
- [sgcl::office](../README.md)
- [family::error](../../core/family/error.md): the family of the library's errors, taken by `const req::declares<family::error> auto&`
