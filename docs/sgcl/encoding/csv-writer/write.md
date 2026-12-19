[sgcl](../../README.md) › [encoding](../README.md) › [csv](../csv/README.md) › [writer](README.md)

# sgcl::encoding::csv::writer::write

```cpp
const writer& write(std::initializer_list<string> fields) const;                             // (1)
const writer& write(const row& r) const;                                                     // (2)
template<class R>
requires std::ranges::input_range<const R&>
    && (std::is_convertible_v<std::ranges::range_reference_t<const R&>, std::string_view>
        || std::is_convertible_v<std::ranges::range_reference_t<const R&>, string>
        || std::is_same_v<std::remove_cvref_t<std::ranges::range_reference_t<const R&>>,
                          string_slice>)
const writer& write(const R& fields) const;                                                  // (3)
template<class T>
const writer& write(const T& record) const;                                                  // (4)
template<class T>
const writer& write(const T& record, const mapper_view<T>& view) const;                      // (5)
```

Writes a record, Go's `Write`: the fields one after another with the separator between them, each quoted when it
holds the separator, a quote, `'\r'` or `'\n'`, starts with a space or is `\.`, a quote inside doubled, and the
record's line ending after them. A record of one empty field is written `""`, where Go writes an empty line that a
reader would pass over, and a first field that starts with the options' comment character is quoted, so that a
reader of the same options reads the record, as is a first field that starts with U+FEFF, so that a reader does
not pass it over as a byte order mark; a record of no fields is an empty line, which a reader passes over. The
text is gathered in the writer; [flush](flush.md) hands it to the stream.

1. The fields of a list: `w.write({"a", "b"})`.
2. The fields of a [row](../csv-row/README.md) as it was read, with this writer's separator.
3. The fields of any range of texts: a `vector<string>`, a vector of `std::string`, of `const char*`, of slices, of
   `string_view`s.
4. The fields of a value of a type with `describe(field_list&)` ([field_list](../../core/field_list/README.md)), in the order
   `describe` names them; takes part only when `T` has `describe`, a method or a free function. The first such
   record writes the header of the field names before it. A field is written as one text: a number in decimal,
   NaN and the infinities as `NaN`, `+Inf`, `-Inf`, a boolean `true` or `false`, an enum with `names` by its name,
   a type with `to_text` by its text, an empty optional as an empty field. A field of any other kind (a container,
   a structure) writes nothing more: the writer keeps `unsupported_value` and [flush](flush.md) returns it.
5. The fields of a value through a [view](../../core/mapper_view/README.md) of its type: the view's readable
   entries, in its order, a computed one by its getter; the first such record writes the header of their names. A
   field of a record type is written as its view's value form; one without has no text, as (4) says.

Once the writer holds that mistake, or the failure of its stream, nothing more reaches the stream and nothing more
is gathered: a record written then is dropped, and every `flush` returns the first.

## Parameters

| Parameter | Description |
|---|---|
| `fields` | the texts of the record |
| `r` | a record read |
| `record` | a value whose fields are the record |
| `view` | (5) the view the record is written through |

## Return value

`*this`, so that writes chain: `w.write({"a"}).write({"b"})`.

## Complexity

Linear in the length of the fields.

## Exceptions

- (1–5) `std::logic_error` when the handle is empty (default-constructed).
- (3) What the conversion of an element to text throws.
- (4) What `describe` of `T` throws.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

#include <cmath>

using namespace sgcl;

struct sample {
    string label;
    double value = 0;
    optional<int> rank;

    void describe(field_list& f) {
        f.add("label", label);
        f.add("value", value);
        f.add("rank", rank);
    }
};

int main() {
    encoding::csv::writer w(io::stdout);
    w.write(sample{"first, best", 0.1, 1}).write(sample{"none", NAN, nullopt});
    w.write(vector<string>{"\\.", "a\"b"});

    encoding::csv::reader r("x;y\n");
    w.write(r.next().value());
    w.flush().value();
}
```

Output:

```text
label,value,rank
"first, best",0.1,1
none,NaN,
"\.","a""b"
x;y
```

## See also

- [flush](flush.md): the text into the stream
- [csv::save](../csv/save.md): values into a file
- [reader::read\<T\>](../csv-reader/read.md): a record read back as a value
- [sgcl::encoding::csv::writer](README.md)
