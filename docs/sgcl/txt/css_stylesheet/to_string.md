[sgcl](../../README.md) › [txt](../README.md) › [css_stylesheet](README.md)

# sgcl::txt::css_stylesheet::to_string

```cpp
string to_string() const;
```

The sheet written out: a rule a line, a block's declarations as `name: value;` a line each, nested rules indented in
their parent's block (two spaces a level, at most 32: a line never costs its depth), an at-rule of no grammar known with its block's text. The same sheet read again writes the same
text; a token that would run on past where it stands (a string, a `url(` or a comment the end of the text closed) is
closed.

## How it works

The text is written once, straight into the string returned: no `std::string` between, and no copy at the end but for a
text that fills less than half of its room, which goes into a string of its exact size. Its room doubles as it grows,
each doubling copying what was written so far into the new room (fewer than 2n characters copied in all), the rooms of a
text of n characters adding up to less than 4n, and the string returned keeps at most as much room again as its length.

## Parameters

None.

## Return value

The text.

## Complexity

Linear in the sheet.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    print("{}", txt::css_stylesheet::parse("a,b{color:red;margin:0!important}@media x{.y{z:1}}").to_string());
    return 0;
}
```

Output:

```text
a,b {
  color: red;
  margin: 0 !important;
}
@media x {
  .y {
    z: 1;
  }
}
```

## See also

- [minify_css](../minify_css.md): the fewest bytes instead
- [css_stylesheet](README.md)
