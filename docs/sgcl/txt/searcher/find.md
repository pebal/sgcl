[sgcl](../../README.md) › [txt](../README.md) › [searcher](README.md)

# sgcl::txt::searcher::find

```cpp
size_t find(string_view text, size_t from = 0) const;
```

Finds the first occurrence of the pattern in the text at or after the byte `from`, as `std::string::find` does with
the pattern given each time.

The text is only read, so it is taken as a [string_view](../../core/aliases.md), the standard's view, and read where
it lies: a string or a piece of one, a `std::string`, a literal, a `char*` or a `const char*`, each up to its NUL. A
null pointer and an array without a NUL are not texts here, as for `std::string_view`. One form for every text, so
that none of them has two to choose from. A string or a slice passed costs no barrier at the call: its data and size
are read.

An empty pattern is found at `from` while `from` is not past the end of the text, as it is in a `std::string`.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text to search |
| `from` | the byte the search starts at |

## Return value

The byte position of the first occurrence at or after `from`, or `npos` when there is none.

## Complexity

About *n/m* steps on ordinary text, *n* the bytes after `from` and *m* the length of the pattern; *n·m* at worst.

## Exceptions

`std::logic_error` on an empty searcher (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::searcher needle("ść");
    string text = "miłość i radość";
    for (size_t at = needle.find(text); at != npos; at = needle.find(text, at + 1)) {
        print("{} ", at);
    }
    println();
    println("{}", txt::searcher("").find("abc", 3));
}
```

Output:

```text
5 16 
3
```

## See also

- [contains](contains.md): whether there is an occurrence
- [count](count.md): the number of occurrences
- [sgcl::txt::searcher](README.md)
