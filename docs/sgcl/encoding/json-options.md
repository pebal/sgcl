[sgcl](../README.md) › [encoding](README.md) › [json](json/README.md)

# sgcl::encoding::json::options

```cpp
#include <sgcl/encoding/json.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class json {
    public:
        struct options {
            uint32_t max_depth = 512;
            bool allow_duplicate_keys = false;
            bool allow_invalid_utf8 = false;
            bool keep_number_text = false;
            bool reject_unknown_fields = false;
            size_t max_token_size = size_t(64) << 20;
            bool comments = false;
            bool trailing_commas = false;
            bool json5 = false;
        };
    };
}
```

`sgcl::encoding::json::options` is what a parse accepts: [parse](json/parse.md), [as](json/as.md), the
[reader](json-reader/README.md). The defaults are those of Go's v2: invalid UTF-8, a lone surrogate and a key given twice
in one object are errors, and the unknown fields of a typed read are skipped. A plain struct: set the fields that
differ and pass it. Three of them read what people write by hand rather than strict JSON: the comments and trailing
commas of JSONC (VS Code's settings, `tsconfig.json`) and the whole of [JSON5](https://spec.json5.org/).

## Rules

- `options` is plain data and holds no pointer: it lives anywhere, and a constant of it may be global.
- A task's [async_parse](json/parse.md) takes its options by value, so the caller's may be gone when it runs.
- **JSONC and JSON5 are read as the strict JSON they stand for**: the text is translated first and read by the same
  parser, so a text without these options costs nothing more, and an error is at its place in the text as written,
  its line and column too. `comments` and `trailing_commas` change no byte's place (a comment and a trailing comma
  become spaces); with `json5` the places are taken back through the translation.
- **A stream** with one of the three is read whole first, as such files are small and written by hand: at most
  `max_token_size` + 1 bytes of it, the byte past `max_token_size` being `out_of_range`. The text is then translated
  and tokenized: memory at the peak about 3 bytes a byte of the stream (the bytes as they are gathered, the text and
  its translation), time linear in the stream. A [reader](json-reader/README.md)'s tokens are those of the strict
  JSON (`0x1F` is the number `31`, `'a'` the string `a`).
- **JSON5's Infinity and NaN** have no JSON value: a [json](json/README.md) cannot hold them, and reading one into a
  value is `unsupported_value`; read into a `double` or `float` field of a typed read they are the double's. A
  number past a double's range is Infinity, as JavaScript reads it.

## Member objects

| Object | Description |
|---|---|
| `max_depth` | how deep arrays and objects may nest, inside one another: `depth_limit` past it; 512 |
| `allow_duplicate_keys` | a key given twice in one object is taken, the last one winning in its place, rather than `duplicate_key` (Go's v2 `AllowDuplicateNames`); `false` |
| `allow_invalid_utf8` | invalid UTF-8 in a string, a lone surrogate `\uD800` too, is taken as U+FFFD rather than `invalid_utf8` or `invalid_escape` (Go's v2 `AllowInvalidUTF8`); `false` |
| `keep_number_text` | a number that is not an integer literal is kept as its literal rather than rounded to a double, for amounts that cannot pass through one: [number_text](json/number_text.md) gives it, and one out of a double's range (`1e400`) is no error (Go's `UseNumber`); `false` |
| `reject_unknown_fields` | a typed read ([parse](json/parse.md)`<T>`, [as](json/as.md)`<T>`, the reader's `read<T>`): a key no field has is `unknown_field` (the key `""` among them), with that key's path (`/home/zip`), rather than skipped (Go's `DisallowUnknownFields`); `false` |
| `comments` | `//` to the end of the line and `/* */` are white space, as in JSONC; an unclosed `/*` is `unexpected_end`; `false` |
| `trailing_commas` | one `,` after the last element of an array or the last member of an object, as in JSONC; `[,]` and `[1,,]` are still errors; `false` |
| `json5` | JSON5 1.0.0 whole, comments and trailing commas with it: keys that are identifiers (`{port: 80}`), strings in single quotes, the escapes `\v`, `\0`, `\xHH` and of any character, line continuations, hexadecimal numbers, a leading `+`, a point without digits on a side (`.5`, `5.`), `Infinity` and `NaN`, and JSON5's white space (NBSP, BOM, U+2028, U+2029 and the spaces of Unicode). A number right after a number, a word or a point (`[1+2]`, `[0x1.5]`, `[1Infinity]`) and an identifier key with a `\u` escape of a character no identifier holds (`{\u0020: 1}`) are `syntax`, as in the reference parser; `false` |
| `max_token_size` | what a [reader](json-reader/README.md) of a stream holds at once, a token or a value read whole: a token of this many bytes is read, and one the reader holds more of and still asks more for is `out_of_range`; a token whole in the block a read filled is not measured. The keys the objects still open keep for the check of a key given twice, with 40 bytes of each key's entry, weigh against it too (`out_of_range` past it), so an object that never closes holds no more; 64 MiB |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string text = R"({"price": 21.5, "price": 19.990000000000000001})";
    println(encoding::json::parse(text).error().message());

    encoding::json::options o;
    o.allow_duplicate_keys = true;
    o.keep_number_text = true;
    encoding::json doc = encoding::json::parse(text, o);
    println(doc.to_string());

    o.max_depth = 2;
    println(encoding::json::parse("[[[1]]]", o).error().message());
}
```

Output:

```text
1:17: duplicate key "price"
{"price":19.990000000000000001}
1:3: nesting deeper than 2
```

A configuration file of JSON5:

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::json::options o;
    o.json5 = true;
    auto cfg = encoding::json::parse(R"({
        // the server
        host: 'localhost',
        port: 0x1F90,
        ratio: .5,
        tags: ['a', 'b',],
    })", o);
    println(cfg->to_string());
    println(encoding::json::parse("{host: 'x', port: 80 tags: []}", o).error().message());
}
```

Output:

```text
{"host":"localhost","port":8080,"ratio":0.5,"tags":["a","b"]}
1:22: invalid character 't' after an object member, expected ',' or '}'
```

## See also

- [parse](json/parse.md): a text or a stream read
- [style](json-style.md): how a value is written
- [sgcl::encoding::json](json/README.md)
