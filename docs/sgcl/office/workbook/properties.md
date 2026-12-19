[sgcl](../../README.md) › [office](../README.md) › [workbook](README.md)

# sgcl::office::workbook::properties

```cpp
expected<sorted_map<string, string>, error> properties() const;
```

The document's properties it has, by name: `title`, `subject`, `creator`, `description`, `keywords`,
`last_modified_by`, `created`, `modified`, and of XLSX `category` (XLSX's `docProps/core.xml`, ODS's `meta.xml`; the
dates as the file writes them). A workbook with none gives an empty map.

## Parameters

None.

## Return value

The properties, or the [error](../error/README.md) of reading their part (of an encrypted workbook whose bytes
nothing authenticates, `wrong_password` with the one message of [open](open.md#how-it-works)).

## Complexity

Linear in the bytes of the part.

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

    auto properties = workbook.properties().value();
    for (const auto& [name, value] : properties) {
        println("{}: {}", name, value);
    }
}
```

Output:

```text
creator: Ann
title: Rates
```

## See also

- [sgcl::office::workbook](README.md)
