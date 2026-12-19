[sgcl](../../README.md) › [office](../README.md) › [sheet](README.md)

# sgcl::office::sheet::rows_as

```cpp
template<class T>
generator<expected<T, error>> rows_as(const mapper<T>& m = mapper<T>()) const;
```

The sheet's rows as values of `T`: the first row holds the headers, matched to the names of `T`'s entries (its
`describe(field_list&)`, or the [mapper](../../core/mapper/README.md) given); every row after it is a `T`, each cell
under a matched header put into its entry. A cell under no entry's name is passed over, an entry with no cell keeps
its default, an empty cell leaves the entry as it is.

A number fills a number (an integer only when it is whole and in the entry's range), a boolean, or a
[datetime](../../time/datetime/README.md) (a date's serial through the workbook's date system); a date fills a
datetime; a text fills a text, or any entry that reads its text (an enumeration's name, a datetime in RFC 3339); the
other kinds fill a text as they show.

## Parameters

| Parameter | Description |
|---|---|
| `m` | the entries' names and how they are set; `T`'s own by default |

## Return value

A generator of values; its last element the [error](../error/README.md) when a row failed: `type_mismatch` with the
cell for a value its entry does not take (`"B3: amount: a cell of another type than the field's"`), or a value out
of the entry's range, and the errors of [rows](rows.md). `type_mismatch` too for a `T` with neither a view nor
`describe`.

## Complexity

Linear in the bytes of the sheet's part and in its cells; the headers are matched once.

## Exceptions

`std::logic_error` when the sheet is an empty handle (default-constructed), at the call: no generator is made.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

struct price {
    string item;
    double amount = 0;

    void describe(field_list& f) {
        f.add("item", item);
        f.add("price", amount);
    }
};

int main() {
    io::buffer book;
    auto w = office::workbook_writer::create(book).value();
    w.add_sheet("Prices");
    w.write_row({"item", "price"});
    w.write_row({"pen", 1.5});
    w.write_row({"cup", 4.25});
    if (auto done = w.close(); !done) println("{}", done.error().message());
    auto workbook = office::workbook::from_bytes(book.data()).value();

    for (auto& p : workbook.sheet_at(0)->rows_as<price>()) {
        println("{}: {}", p->item, p->amount);
    }
}
```

Output:

```text
pen: 1.5
cup: 4.25
```

## See also

- [read_sheet](../read_sheet.md): the first sheet of a file as a vector
- [workbook_writer::write_rows](../workbook_writer/write_rows.md): the other way
- [sgcl::office::sheet](README.md)
