[sgcl](../../README.md) › [txt](../README.md) › [html_stencil_set](README.md)

# sgcl::txt::html_stencil_set::parse

```cpp
static expected<html_stencil_set, stencil_error> parse(const stencil_files& files) noexcept;    // (1)
static expected<html_stencil_set, stencil_error> parse(const stencil_files& files,              // (2)
                                                  const stencil_functions& functions);
```

1. Reads every file of `files` ([html_stencil](../html_stencil/README.md)'s syntax and escaping, with `define`, `template` and `block`)
   and links every call to the template of its name, with the built-in functions.
2. The same with a table of functions ([stencil_functions](../stencil_functions/README.md)), copied.

- (1–2) A call is linked for each file that may be rendered: the defines of that file first, then those of the file
  whose template is running, then the files by their names and the defines of the files whose name (its last part
  after a /) begins with `_`. A name no file defines and no file is called is an error of the parse; a file whose
  reach meets a name only other pages define parses, and its [render](render.md) answers the error. Each template is read in the HTML context of each call of it, a copy for each, and must end in the context it began in.

## How it works

Each file is parsed once into the steps of a template, as [html_stencil::parse](../html_stencil/parse.md)
parses one, its defines and blocks into templates of its own after the main one, its calls into a table. The set then
numbers every name once (a hash table under a keyed hash), links each call to its file's define or to the set's
name, and walks the reach of each file that has entries — the file and, for a shared file, each of its defines — once,
all its entries together: the calls of one file resolve alike for each of them. The walk is a stack of the templates
it reaches, each looked at once; the entries that reach a call no template answers are found by one walk back from
those calls. So a file's walk is linear in the templates and calls it reaches, and a parse costs the sum over the
files: pages that each reach a long shared chain walk the chain once a page. Past 2^24 templates and calls walked,
counted over every file, the parse is refused. An html set reads a template once for each HTML context a call enters it in, at most 16
times the steps of the files in all (a set past that is refused). Nothing is looked up by text at a render.

## Parameters

| Parameter | Description |
|---|---|
| `files` | the files: a name to its source |
| `functions` | (2) the functions a pipeline may call |

## Return value

The set, or the first error, its [file](../stencil_error/file.md) the file it is in; past 2^24 templates and calls
reached, counted over every file: "the templates the files of the set reach pass 2^24, counted over every file".

## Complexity

Linear in the sources' bytes, plus for each file the templates and calls it reaches (at most 2^24 in all).

## Exceptions

(2) What the copy of a function of the table throws.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::stencil_files files;
    files.insert_or_assign("layout", "<main>{{ block \"content\" . }}nothing{{ end }}</main>");
    files.insert_or_assign("a", "{{ define \"content\" }}A: {{ .v }}{{ end }}{{ template \"layout\" . }}");
    files.insert_or_assign("b", "{{ define \"content\" }}B: {{ .v }}{{ end }}{{ template \"layout\" . }}");
    auto set = txt::html_stencil_set::parse(files).value();
    println("{}", set.render("a", txt::object{{"v", "<1>"}}).value());
    auto bad = txt::html_stencil_set::parse(txt::stencil_files{{"x", "{{ template \"y\" }}"}});
    println("{}: {}", bad.error().file(), bad.error().message());
    return 0;
}
```

Output:

```text
<main>A: &lt;1&gt;</main>
x: no template of that name in the set
```

## See also

- [render](render.md)
- [html_stencil_set](README.md)
