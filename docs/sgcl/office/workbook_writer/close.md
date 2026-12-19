[sgcl](../../README.md) › [office](../README.md) › [workbook_writer](README.md)

# sgcl::office::workbook_writer::close

```cpp
expected<void, error> close();
```

The workbook finished: the last sheet's part ended, the shared strings, the styles, the workbook part and the
package's other parts written (ODS: `content.xml` with every row, then the others), and a file made by
`create(path)` closed. A workbook written with a password is encrypted here, whole, and only then written to the
file or the stream. A workbook with no sheet gets an empty `Sheet1`. What the writer kept for writing (the
strings, the styles, the rows of ODS, the package and the keys of a password) is let go. Called again, it gives
the same result.

## Parameters

None.

## Return value

Nothing, or the [error](../error/README.md): the error kept from a call before (the file closed all the same, no
valid file left), `invalid_argument` when every sheet is hidden, a failure of the stream or of the file's close
(`io`).

## Complexity

Linear in the shared strings and the styles; for ODS in the bytes of every row; with a password, in the bytes of the
package.

## Exceptions

`std::logic_error` when the writer is an empty handle (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    io::buffer book;
    auto w = office::workbook_writer::create(book).value();
    w.add_sheet("Sheet1");
    w.write_row({"a", "b"});
    println("{} {}", w.close().has_value(), book.size() > 0);
    println(w.write_row({"c"}).error().message());

    io::buffer hidden;
    auto h = office::workbook_writer::create(hidden).value();
    h.add_sheet("Secret", {.hidden = true});
    println(h.close().error().message());
}
```

Output:

```text
true true
write_row after close
every sheet hidden: a workbook shows one at least
```

## See also

- [create](create.md)
- [sgcl::office::workbook_writer](README.md)
