[sgcl](../../README.md) › [office](../README.md) › [workbook](README.md)

# sgcl::office::workbook::defined_names

```cpp
sorted_map<string, cell_range> defined_names() const;
```

The names that stand for one range of cells (`vat` for `Rates!$B$1`), by name; a name of one sheet only is
`"Sheet1!name"`. A name of anything else — a formula, a constant, several ranges — is left out, as are the names
Excel keeps for itself (a filter's range, a print area). The range's sheet is not given.

## Parameters

None.

## Return value

The names and their ranges.

## Complexity

Linear in the names (they were read when the workbook was opened).

## Exceptions

`std::logic_error` when the workbook is an empty handle (default-constructed).

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    string ns = "http://schemas.openxmlformats.org/";
    string rels = "<Relationships xmlns=\"" + ns + "package/2006/relationships\">";
    string rel = "officeDocument/2006/relationships";
    io::buffer book;
    compress::zip::writer z(book);
    auto part = [&](const string& name, const string& xml) { z.add(name, xml.as_span()); };
    part("_rels/.rels", rels + "<Relationship Id=\"r1\" Target=\"xl/workbook.xml\" "
         "Type=\"" + ns + rel + "/officeDocument\"/><Relationship Id=\"r2\" "
         "Target=\"docProps/core.xml\" Type=\"" + ns + "package/2006/relationships/"
         "metadata/core-properties\"/></Relationships>");
    part("xl/workbook.xml", "<workbook xmlns=\"" + ns + "spreadsheetml/2006/main\" "
         "xmlns:r=\"" + ns + rel + "\"><workbookPr date1904=\"1\"/><sheets><sheet "
         "name=\"Rates\" sheetId=\"1\" r:id=\"s1\"/></sheets><definedNames>"
         "<definedName name=\"vat\">Rates!$B$1</definedName></definedNames></workbook>");
    part("xl/_rels/workbook.xml.rels", rels + "<Relationship Id=\"s1\" "
         "Target=\"worksheets/a.xml\" Type=\"" + ns + rel + "/worksheet\"/>"
         "</Relationships>");
    part("xl/worksheets/a.xml", "<worksheet xmlns=\"" + ns + "spreadsheetml/2006/main\">"
         "<sheetData><row r=\"1\"><c r=\"B1\"><v>0.23</v></c></row>"
         "</sheetData></worksheet>");
    part("docProps/core.xml", "<cp:coreProperties xmlns:cp=\"" + ns + "package/2006/"
         "metadata/core-properties\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
         "<dc:title>Rates</dc:title><dc:creator>Ann</dc:creator></cp:coreProperties>");
    if (auto done = z.close(); !done) println("{}", done.error().message());
    auto workbook = office::workbook::from_bytes(book.data()).value();

    for (const auto& [name, range] : workbook.defined_names()) {
        println("{} = {}", name, range.to_string());
    }
    auto sheet = workbook.sheet_at(0).value();
    println(sheet.read_all().value()[0][1].number());
}
```

Output:

```text
vat = B1
0.23
```

## See also

- [cell_range](../cell_range/README.md)
- [sgcl::office::workbook](README.md)
