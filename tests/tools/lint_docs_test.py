#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The test of tools/lint_docs.py: the rules of the families (DESIGN 793, 796).

A scratch tree is written: the headers of two modules — core with its
family.h (a tag, `families`, `family_traits`, the concepts of `namespace
req`) and a provider in a page of its own; demo with a plain tag and a
kinded one, a provider `template<class D>` with a method page, an interface
value (`const detail::SourceTable* _table`), a class that derives the
provider and declares families through `sgcl::families<…>`, and one that
declares them through a detail alias — and the pages of both, one passing
page of every kind: the families README and a tag page, the providers
README, a provider in a directory and one in a page, a value page, a class
page with its `#### From` group and its families line, the README and the
pages of core's req/.

The tool runs over the whole tree (`--root`): the passing tree gives 0
findings, and so does each change of VARIANTS (the provider derived through
a base of detail, through an alias of detail, and core's provider through a
base of `sgcl::detail`). Then every mistake of the list MISTAKES is made in a copy of the
tree, one at a time, and the tool must report exactly the pages and rules
the mistake names — a missing finding and an extra one both fail: a tag
without a page and a page without a tag, a title with `K` for the header's
`T`, a missing `## Value` and sections out of order, a contract of three
columns, `## Provider` without the link, a row of a README missing or too
many, a provider titled `<Derived>`, `req::declares<` in a provider's
program, `## Families` in the providers README, a `req/` outside core and a
family's page in core's req/, `#### From mixin::reader` for demo's provider,
a group of a provider the class does not derive (itself or through a base
of detail, in demo and in core, whose detail classes stand in `sgcl::detail`),
a provider page without `## Rules`, an unlinked row, a class
without its group, a names block without the families line, one that
misses a tag and one that lists a tag the header does not, a value page without `logic_error` or the lvalue, each
removed form in prose and in a program, a quoted include of a header of the tree in a names
block, in its remark and in a program (a quoted name of no file of the tree passes; DESIGN 1024), a
citation of the record of decisions, of a rule file, of `.agent/` and of a package's number, in a reference page, in a
program's comment, over a line break, and in the pages outside docs/sgcl that a whole run reads for that rule alone. The
results a program drops (STYLE, section 2;
DESIGN 981): a `(void)` cast of a call, one before a [[nodiscard]] call without
its mark, the mark on a call that is not [[nodiscard]], a cast spread over
lines in a lambda; a bare close() of a sink declared by its type, made by a
function of the module, reached through a pointer, an async_close() with
co_await and with wait(); and the trees that pass: the marked cast, a cast in a
string and in a comment, closes that are checked, that return nothing, that
belong to a type the program defines or to a receiver the tool cannot follow,
and a tree whose baseline lists the page. --update-baseline is run on a tree and
the rows it writes compared. A tree without sgcl/ must stop the tool with
status 2.

  tests/tools/lint_docs_test.py [--tool PATH] [--keep DIR]

--tool runs another version of the tool on the same trees, copied into
their tools/ (the version of 19ba6883d finds none of the mistakes of the
families: it has no rule of them). --keep writes the trees into DIR and
leaves them. The exit status is 0 when every case passes.
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))

CPP = '```cpp'
END = '```'

# ---------------------------------------------------------------------------------------------------------------
# The passing tree

FILES = {
    'sgcl/core/family.h': '''\
#pragma once
namespace sgcl::inline v1 {
template<class... F> struct families {};
template<class T> struct family_traits {};
namespace family {
struct text {
    template<class T> static constexpr bool contract = true;
};
}
namespace req {
template<class T, class F> concept declares = true;
template<class T> concept equatable = true;
}
}
''',
    'sgcl/core/mixin/text.h': '''\
#pragma once
namespace sgcl::inline v1::mixin {
template<class D> class text {
public:
    text() = default;
};
}
''',
    'sgcl/demo/family.h': '''\
#pragma once
namespace sgcl::inline v1::demo::family {
struct reader {
    template<class T> static constexpr bool contract = true;
};
template<class T> struct elements {
    template<class U> static constexpr bool contract = true;
};
}
''',
    'sgcl/demo/mixin/reader.h': '''\
#pragma once
namespace sgcl::inline v1::demo::mixin {
template<class D> class reader {
public:
    int read_all() const { return 0; }
};
}
''',
    'sgcl/demo/source.h': '''\
#pragma once
#include <sgcl/demo/family.h>
namespace sgcl::inline v1::demo {
namespace detail { struct SourceTable; }
class source {
public:
    using families = sgcl::families<family::reader>;
    int read_all() const;
private:
    const detail::SourceTable* _table = nullptr;
};
}
''',
    'sgcl/demo/file.h': '''\
#pragma once
#include <sgcl/demo/mixin/reader.h>
namespace sgcl::inline v1::demo {
class file final
    : public mixin::reader<file> {
public:
    using families = sgcl::families<family::reader, family::elements<char>>;
};
}
''',
    'sgcl/demo/buffer.h': '''\
#pragma once
namespace sgcl::inline v1::demo {
namespace detail { template<class T> struct BufferFamilies; }
template<class T> class buffer {
public:
    using families = typename detail::BufferFamilies<T>::type;
};
}
''',
    'sgcl/demo/results.h': '''\
#pragma once
namespace sgcl::inline v1::demo {
class sink final {
public:
    expected<void, error> close() const;
    async::task<expected<void, error>> async_close() const;
    void write();
};
class lamp final {
public:
    void close() const;
};
sink open_sink();
[[nodiscard]] bool verify(int x);
int flush();
}
''',
    'tools/box_types.txt': '''\
# the pages of the types that hold a tracked word
docs/sgcl/demo/source/README.md
''',
    'docs/sgcl/README.md': '''\
# The modules of sgcl

| Module | Description |
|---|---|
| [core](core/README.md) | The core of the tree. |
| [demo](demo/README.md) | A module of the test. |
''',
    'docs/sgcl/core/README.md': f'''\
[sgcl](../README.md) › core

# sgcl::core

{CPP}
#include <sgcl/core.h>   // namespace sgcl
{END}

The core of the tree.

## Classes

| Class | Header | Description |
|---|---|---|
| [box](box/README.md) | `sgcl/core/box.h` | A value that keeps a tracked word anywhere. |

## Mixins

| Mixin | Header | Description |
|---|---|---|
| [text](mixin/text.md) | `sgcl/core/mixin/text.h` | The provider of `family::text`. |

## Families

| Family | Header | Description |
|---|---|---|
| [text](family/text.md) | `sgcl/core/family.h` | A class that gives its characters. |

## Requirements

| Requirement | Header | Description |
|---|---|---|
| [declares](req/declares.md) | `sgcl/core/family.h` | A class declares a family and meets its contract. |
| [equatable](req/equatable.md) | `sgcl/core/family.h` | Two values compare with `==`. |

## See also

- [The modules](../README.md)
''',
    'docs/sgcl/core/box/README.md': f'''\
[sgcl](../../README.md) › [core](../README.md) › box

# sgcl::box\\<T\\>

{CPP}
#include <sgcl/core/box.h>   // or <sgcl/core.h>

namespace sgcl {{
    template<class T> class box;
}}
{END}

A value that keeps a tracked word outside a stack or a managed object.

## See also

- [The core](../README.md)
''',
    'docs/sgcl/core/family/README.md': f'''\
[sgcl](../../README.md) › [core](../README.md) › family

# sgcl::family

{CPP}
#include <sgcl/core/family.h>   // namespace sgcl::family; or <sgcl/core.h>

namespace sgcl::family {{
    struct text;  // as_string() or as_slice()
}}
{END}

The families of core.

## The rules

A class declares its families in one line.

## Families

| Family | Header | Description |
|---|---|---|
| [text](text.md) | `sgcl/core/family.h` | A class that gives its characters. |

## What each class declares

| Class | Declares |
|---|---|
| None | None |

## See also

- [The providers](../mixin/README.md)
''',
    'docs/sgcl/core/family/text.md': f'''\
[sgcl](../../README.md) › [core](../README.md) › [family](README.md)

# sgcl::family::text

{CPP}
#include <sgcl/core/family.h>   // or <sgcl/core.h>

namespace sgcl::family {{
    struct text;  // as_string() or as_slice()
}}
{END}

A class that gives its characters. The family is static.

## Contract

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `as_string` | `string as_string() const` | The characters. | One of two forms | O(1) |

## Implications

None.

## Provider

The provider [mixin::text](../mixin/text.md) derives the other form.

## Value

None. The family is called per character.

## The form of a function

`const req::declares<family::text> auto&`.

## A class of the program

The families line and the contract.

## Satisfied by

No class of the tree.

## Example

{CPP}
#include <sgcl/core.h>
#include <print>

int main() {{
    std::println("{{}}", sgcl::req::equatable<int>);
}}
{END}

## See also

- [The families](README.md)
''',
    'docs/sgcl/core/mixin/README.md': f'''\
[sgcl](../../README.md) › [core](../README.md) › mixin

# sgcl::mixin

{CPP}
#include <sgcl/core/mixin/text.h>   // namespace sgcl::mixin
{END}

The providers of core.

## The rules

A provider is a flat base.

## Mixins

| Mixin | Header | Description |
|---|---|---|
| [text](text.md) | `sgcl/core/mixin/text.h` | The provider of `family::text`. |

## Who derives what

| Class | Mixin | What it gives the class |
|---|---|---|
| None | None | None |

## See also

- [The families](../family/README.md)
''',
    'docs/sgcl/core/mixin/text.md': f'''\
[sgcl](../../README.md) › [core](../README.md) › [mixin](README.md)

# sgcl::mixin::text\\<D\\>

{CPP}
#include <sgcl/core/mixin/text.h>

namespace sgcl::mixin {{
    template<class D> class text;
}}
{END}

The provider of [family::text](../family/text.md).

## Rules

The class's own method hides the provider's.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The final class. |

## Example

{CPP}
#include <sgcl/core.h>

int main() {{
}}
{END}

## See also

- [The family](../family/text.md)
''',
    'docs/sgcl/core/req/README.md': f'''\
[sgcl](../../README.md) › [core](../README.md) › req

# sgcl::req

{CPP}
#include <sgcl/core/family.h>   // namespace sgcl::req
{END}

The requirements that are not families.

## Requirements

| Requirement | Header | Description |
|---|---|---|
| [declares](declares.md) | `sgcl/core/family.h` | A class declares a family. |
| [equatable](equatable.md) | `sgcl/core/family.h` | Two values compare with `==`. |

## See also

- [The families](../family/README.md)
''',
    'docs/sgcl/core/req/declares.md': f'''\
[sgcl](../../README.md) › [core](../README.md) › [req](README.md)

# sgcl::req::declares

{CPP}
#include <sgcl/core/family.h>

namespace sgcl::req {{
    template<class T, class F> concept declares;  // T lists F and meets its contract
}}
{END}

Membership of a family.

## Satisfied by

A class that lists the family.

## Example

{CPP}
#include <sgcl/core.h>
#include <print>

int main() {{
    std::println("{{}}", sgcl::req::declares<int, sgcl::family::text>);
}}
{END}

## See also

- [The families](../family/README.md)
''',
    'docs/sgcl/core/req/equatable.md': f'''\
[sgcl](../../README.md) › [core](../README.md) › [req](README.md)

# sgcl::req::equatable

{CPP}
#include <sgcl/core/family.h>

namespace sgcl::req {{
    template<class T> concept equatable;  // a == b
}}
{END}

Two values compare with `==`.

## Satisfied by

`int`.

## Example

{CPP}
#include <sgcl/core.h>
#include <print>

int main() {{
    std::println("{{}}", sgcl::req::equatable<int>);
}}
{END}

## See also

- [The requirements](README.md)
''',
    'docs/sgcl/demo/README.md': f'''\
[sgcl](../README.md) › demo

# sgcl::demo

{CPP}
#include <sgcl/demo.h>   // namespace sgcl::demo
{END}

A module of the test.

## Classes

| Class | Header | Description |
|---|---|---|
| [buffer](buffer/README.md) | `sgcl/demo/buffer.h` | Families through an alias. |
| [file](file/README.md) | `sgcl/demo/file.h` | A reader. |
| [source](source/README.md) | `sgcl/demo/source.h` | The value of the readers. |

## Mixins

| Mixin | Header | Description |
|---|---|---|
| [reader](mixin/reader/README.md) | `sgcl/demo/mixin/reader.h` | The provider of `demo::family::reader`. |

## Families

| Family | Header | Description |
|---|---|---|
| [elements](family/elements.md) | `sgcl/demo/family.h` | Elements with their owner. |
| [reader](family/reader.md) | `sgcl/demo/family.h` | A stream that reads. |

## See also

- [The modules](../README.md)
''',
    'docs/sgcl/demo/family/README.md': f'''\
[sgcl](../../README.md) › [demo](../README.md) › family

# sgcl::demo::family

{CPP}
#include <sgcl/demo/family.h>   // namespace sgcl::demo::family; or <sgcl/demo.h>

namespace sgcl::demo::family {{
    template<class T> struct elements;  // as_slice()
    struct reader;                      // read_all()
}}
{END}

The families of demo.

## The rules

A class declares its families in one line.

## Families

| Family | Header | Description |
|---|---|---|
| [elements](elements.md) | `sgcl/demo/family.h` | Elements with their owner. |
| [reader](reader.md) | `sgcl/demo/family.h` | A stream that reads. |

## What each class declares

| Class | Declares |
|---|---|
| [file](../file/README.md) | `reader`, `elements<char>` |

## See also

- [The providers](../mixin/README.md)
''',
    'docs/sgcl/demo/family/reader.md': f'''\
[sgcl](../../README.md) › [demo](../README.md) › [family](README.md)

# sgcl::demo::family::reader

{CPP}
#include <sgcl/demo/family.h>   // or <sgcl/demo.h>

namespace sgcl::demo::family {{
    struct reader;  // read_all()
}}
{END}

A stream that reads. The family is dynamic.

## Contract

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `read_all` | `int read_all() const` | What is left. | Always | O(n) |

## Implications

None.

## Provider

[demo::mixin::reader](../mixin/reader/README.md) derives nothing yet.

## Value

[demo::source](../source/README.md), made from a handle or a `tracked_ptr`.

## The form of a function

The value, `const&`.

## A class of the program

The families line and the contract.

## Satisfied by

[demo::file](../file/README.md).

## Example

{CPP}
#include <sgcl/demo.h>

int main() {{
}}
{END}

## See also

- [The families](README.md)
''',
    'docs/sgcl/demo/family/elements.md': f'''\
[sgcl](../../README.md) › [demo](../README.md) › [family](README.md)

# sgcl::demo::family::elements\\<T\\>

{CPP}
#include <sgcl/demo/family.h>   // or <sgcl/demo.h>

namespace sgcl::demo::family {{
    template<class T> struct elements;  // as_slice()
}}
{END}

Elements with their owner. The family is static.

## Contract

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `as_slice` | `slice<const T> as_slice() const` | The elements. | Always | O(1) |

## Implications

None.

## Provider

None. A member gives `as_slice()` itself.

## Value

None. The family is called per element.

## The form of a function

`const req::declares<demo::family::elements<T>> auto&`.

## A class of the program

The families line and the contract.

## Satisfied by

[demo::file](../file/README.md).

## Example

{CPP}
#include <sgcl/demo.h>

int main() {{
}}
{END}

## See also

- [The families](README.md)
''',
    'docs/sgcl/demo/mixin/README.md': f'''\
[sgcl](../../README.md) › [demo](../README.md) › mixin

# sgcl::demo::mixin

{CPP}
#include <sgcl/demo/mixin/reader.h>   // namespace sgcl::demo::mixin
{END}

The providers of demo.

## The rules

A provider is a flat base.

## Mixins

| Mixin | Header | Description |
|---|---|---|
| [reader](reader/README.md) | `sgcl/demo/mixin/reader.h` | The provider of `demo::family::reader`. |

## Who derives what

| Class | Mixin | What it gives the class |
|---|---|---|
| [file](../file/README.md) | `reader` | `read_all` |

## See also

- [The families](../family/README.md)
''',
    'docs/sgcl/demo/mixin/reader/README.md': f'''\
[sgcl](../../../README.md) › [demo](../../README.md) › [mixin](../README.md)

# sgcl::demo::mixin::reader\\<D\\>

{CPP}
#include <sgcl/demo/mixin/reader.h>

namespace sgcl::demo::mixin {{
    template<class D> class reader;
}}
{END}

The provider of [demo::family::reader](../../family/reader.md), derived by [demo::file](../../file/README.md).

## Rules

The class's own method hides the provider's.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The final class. |

## Member functions

| Function | Description |
|---|---|
| [read_all](read_all.md) | What is left. |

## Example

{CPP}
#include <sgcl/demo.h>

int main() {{
}}
{END}

## See also

- [The family](../../family/reader.md)
''',
    'docs/sgcl/demo/mixin/reader/read_all.md': f'''\
[sgcl](../../../README.md) › [demo](../../README.md) › [mixin](../README.md) › [reader](README.md)

# sgcl::demo::mixin::reader\\<D\\>::read_all

{CPP}
int read_all() const;
{END}

What is left.

## Parameters

None.

## Return value

What is left.

## Complexity

O(n).

## Exceptions

None.

## Example

{CPP}
#include <sgcl/demo.h>

int main() {{
}}
{END}

## See also

- [The provider](README.md)
''',
    'docs/sgcl/demo/source/README.md': f'''\
[sgcl](../../README.md) › [demo](../README.md) › source

# sgcl::demo::source

{CPP}
#include <sgcl/demo/source.h>   // or <sgcl/demo.h>

namespace sgcl::demo {{
    class source {{
    public:
        using families = sgcl::families<family::reader>;
    }};
}}
{END}

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

The value of [demo::family::reader](../family/reader.md).

## Rules

- It is made from a handle or a `tracked_ptr`; an lvalue of a plain object does not compile.
- Every operation of an empty value but `operator bool` and `==` throws `std::logic_error`.

## How it works

Three words and one indirect call per operation.

## See also

- [The family](../family/reader.md)
''',
    'docs/sgcl/demo/file/README.md': f'''\
[sgcl](../../README.md) › [demo](../README.md) › file

# sgcl::demo::file

{CPP}
#include <sgcl/demo/file.h>   // or <sgcl/demo.h>

namespace sgcl::demo {{
    class file final
        : public demo::mixin::reader<file> {{
    public:
        using families = sgcl::families<family::reader, family::elements<char>>;
    }};
}}
{END}

A reader of the test.

## Member functions

#### From demo::mixin::reader

The provider [demo::mixin::reader](../mixin/reader/README.md) gives:

| Function | Description |
|---|---|
| [read_all](../mixin/reader/read_all.md) | What is left. |

## See also

- [The family](../family/reader.md)
''',
    'docs/sgcl/demo/buffer/README.md': f'''\
[sgcl](../../README.md) › [demo](../README.md) › buffer

# sgcl::demo::buffer\\<T\\>

{CPP}
#include <sgcl/demo/buffer.h>   // or <sgcl/demo.h>

namespace sgcl::demo {{
    template<class T> class buffer {{
    public:
        using families = sgcl::families<family::elements<T>>;
    }};
}}
{END}

Families through an alias of the header.

## See also

- [The module](../README.md)
''',
}

# ---------------------------------------------------------------------------------------------------------------
# The mistakes: (name, edits, expected {(page, rule)}). An edit is (path, old, new): `old` must stand in the file
# exactly once (None writes the file; new None removes it).

FAMILY_RULES = {'family-files', 'family-title', 'family-sections', 'contract-table', 'family-provider',
                'family-readme', 'provider-files', 'provider-title', 'provider-page', 'provider-readme', 'req-dir',
                'from-group', 'from-missing', 'families-line', 'value-page', 'removed-form'}

READER = 'docs/sgcl/demo/family/reader.md'
ELEMENTS = 'docs/sgcl/demo/family/elements.md'
FILE = 'docs/sgcl/demo/file/README.md'
SOURCE = 'docs/sgcl/demo/source/README.md'
PROVIDER = 'docs/sgcl/demo/mixin/reader/README.md'
MIXINS = 'docs/sgcl/demo/mixin/README.md'
FAMILIES = 'docs/sgcl/demo/family/README.md'
TEXT = 'docs/sgcl/core/family/text.md'
BOX = 'docs/sgcl/core/box/README.md'

# core's box with a base of `sgcl::detail` (core's detail classes stand in no module's namespace), and the
# group of core's provider on its page
CORE_BOX = '''\
#pragma once
namespace sgcl::inline v1 {
namespace detail {
template<class D> class BoxBase {
};
}
template<class T> class box
    : public detail::BoxBase<box<T>> {
public:
};
}
'''
TEXT_GROUP = (BOX, '## See also', '## Member functions\n\n#### From mixin::text\n\nThe provider '
                                  '[mixin::text](../mixin/text.md) gives the characters.\n\n## See also')

CITED = 'private-reference'
MISTAKES = [
    ('the record of decisions cited by a number',
     [(FILE, 'A reader of the test.', 'A reader of the test (DESIGN 12).')], {(FILE, CITED)}),
    ('the record of decisions cited, its number on the next line',
     [(FILE, 'A reader of the test.', 'A reader of the test (DESIGN\n12).')], {(FILE, CITED)}),
    ('the file of the record of decisions named',
     [(FILE, 'A reader of the test.', 'A reader of the test, as DESIGN.md says.')], {(FILE, CITED)}),
    ('a rule file cited by a section', [(READER, 'derives nothing yet.', 'derives nothing yet (RULES 3.1).')],
     {(READER, CITED)}),
    ('the rule file of the families cited', [(READER, 'derives nothing yet.', 'derives nothing yet: MIXINS.md §3.')],
     {(READER, CITED)}),
    ('the directory of the rule files named',
     [(FILE, 'A reader of the test.', 'A reader of the test, its notes in `.agent/handoff`.')], {(FILE, CITED)}),
    ('that directory after a path',
     [(FILE, 'A reader of the test.', 'A reader of the test, its notes in `sgcl/.agent/handoff`.')], {(FILE, CITED)}),
    ('two packages by their numbers',
     [(FILE, 'A reader of the test.', 'A reader of the test, held since packages 1576 and 1577.')], {(FILE, CITED)}),
    ('a package by its number, on the next line',
     [(FILE, 'A reader of the test.', 'A reader of the test, held since package\n1576.')], {(FILE, CITED)}),
    ('a citation in the comment of a program',
     [(ELEMENTS, 'int main() {\n}', 'int main() {\n    // DESIGN 12\n}')], {(ELEMENTS, CITED)}),
    ('a citation in the README of the root, read by the run of the whole tree',
     [('README.md', None, '# The tree\n\nOne library (DESIGN 12).\n')], {('README.md', CITED)}),
    ('a citation in docs/README.md, read by the run of the whole tree',
     [('docs/README.md', None, '# The pages\n\nOne library (DESIGN 12).\n')], {('docs/README.md', CITED)}),
    ('a citation in the account of the engine, read by the run of the whole tree',
     [('docs/garbage_collector/README.md', None, '# The engine\n\nOne cycle (DESIGN 12).\n')],
     {('docs/garbage_collector/README.md', CITED)}),
    ('a tag without a page',
     [('sgcl/demo/family.h', 'struct reader {', 'struct writer {\n};\nstruct reader {')],
     {('sgcl/demo/family.h', 'family-files'), (FAMILIES, 'family-readme')}),
    ('a page without a tag',
     [('docs/sgcl/demo/family/closer.md', None, FILES[READER].replace('family::reader\n', 'family::closer\n'))],
     {('docs/sgcl/demo/family/closer.md', 'family-files'), ('docs/sgcl/demo/family/closer.md', 'family-provider')}),
    ('a title with K for the header\'s T',
     [(ELEMENTS, 'family::elements\\<T\\>', 'family::elements\\<K\\>')],
     {(ELEMENTS, 'family-title')}),
    ('a title without the module',
     [(READER, '# sgcl::demo::family::reader', '# sgcl::family::reader')],
     {(READER, 'family-title')}),
    ('a missing ## Value',
     [(READER, '## Value\n\n[demo::source](../source/README.md), made from a handle or a `tracked_ptr`.\n\n', '')],
     {(READER, 'family-sections')}),
    ('sections out of order',
     [(TEXT, '## Implications\n\nNone.\n\n', ''),
      (TEXT, '## Satisfied by\n', '## Implications\n\nNone.\n\n## Satisfied by\n')],
     {(TEXT, 'family-sections')}),
    ('a section of another kind of page',
     [(TEXT, '## See also', '## Notes\n\nA note.\n\n## See also')],
     {(TEXT, 'family-sections')}),
    ('a contract of three columns',
     [(TEXT, '| Member | Signature | Meaning | Condition | Complexity |\n|---|---|---|---|---|\n'
             '| `as_string` | `string as_string() const` | The characters. | One of two forms | O(1) |',
       '| Member | Signature | Meaning |\n|---|---|---|\n| `as_string` | `string as_string() const` | The characters. |')],
     {(TEXT, 'contract-table')}),
    ('a contract without a row',
     [(TEXT, '\n| `as_string` | `string as_string() const` | The characters. | One of two forms | O(1) |', '')],
     {(TEXT, 'contract-table')}),
    ('## Provider without the link of the module\'s provider',
     [(READER, '[demo::mixin::reader](../mixin/reader/README.md) derives nothing yet.', 'None.')],
     {(READER, 'family-provider')}),
    ('## Provider with neither a link nor None.',
     [(ELEMENTS, 'None. A member gives `as_slice()` itself.', 'A member gives `as_slice()` itself.')],
     {(ELEMENTS, 'family-provider')}),
    ('## Value without the link of the value that declares the family',
     [(READER, '[demo::source](../source/README.md), made from a handle or a `tracked_ptr`.', 'None.')],
     {(READER, 'family-provider')}),
    ('## Value of a static family without None.',
     [(ELEMENTS, 'None. The family is called per element.', 'The family is called per element.')],
     {(ELEMENTS, 'family-provider')}),
    ('a row of the families README missing',
     [(FAMILIES, '| [elements](elements.md) | `sgcl/demo/family.h` | Elements with their owner. |\n', '')],
     {(FAMILIES, 'family-readme')}),
    ('a section of the families README missing',
     [(FAMILIES, '## What each class declares\n\n| Class | Declares |\n|---|---|\n'
                 '| [file](../file/README.md) | `reader`, `elements<char>` |\n\n', '')],
     {(FAMILIES, 'family-readme')}),
    ('a provider without a page',
     [('sgcl/demo/mixin/writer.h', None, FILES['sgcl/demo/mixin/reader.h'].replace('reader', 'writer'))],
     {('sgcl/demo/mixin/writer.h', 'provider-files'), (MIXINS, 'provider-readme')}),
    ('a provider page without a header',
     [('docs/sgcl/demo/mixin/closer.md', None,
       FILES['docs/sgcl/core/mixin/text.md'].replace('../../README.md) › [core](../README.md)',
                                                     '../../README.md) › [demo](../README.md)')
                                            .replace('sgcl::mixin::text', 'sgcl::demo::mixin::closer')
                                            .replace('sgcl/core/mixin/text.h', 'sgcl/demo/mixin/closer.h')
                                            .replace('namespace sgcl::mixin', 'namespace sgcl::demo::mixin')
                                            .replace('class text;', 'class closer;')
                                            .replace('[family::text](../family/text.md)',
                                                     '[demo::family::reader](../family/reader.md)')
                                            .replace('(../family/text.md)', '(../family/reader.md)'))],
     {('docs/sgcl/demo/mixin/closer.md', 'provider-files'), ('docs/sgcl/demo/mixin/closer.md', 'removed-form')}),
    ('a provider titled <Derived> for the header\'s <D>',
     [(PROVIDER, '# sgcl::demo::mixin::reader\\<D\\>', '# sgcl::demo::mixin::reader\\<Derived\\>')],
     {(PROVIDER, 'provider-title')}),
    ('a provider page without the link of its family',
     [(PROVIDER, 'The provider of [demo::family::reader](../../family/reader.md), derived',
       'The provider of the readers, derived')],
     {(PROVIDER, 'provider-page')}),
    ('a provider page without ## Template parameters',
     [(PROVIDER, '## Template parameters\n\n| Parameter | Description |\n|---|---|\n| `D` | The final class. |\n\n',
       '')],
     {(PROVIDER, 'provider-page')}),
    ('a provider page without ## Rules',
     [(PROVIDER, '## Rules\n\nThe class\'s own method hides the provider\'s.\n\n', '')],
     {(PROVIDER, 'provider-page')}),
    ('req::declares< in a program of a provider',
     [(PROVIDER, 'int main() {\n}',
       'void f(const sgcl::req::declares<sgcl::demo::family::reader> auto&) {}\n\nint main() {\n}')],
     {(PROVIDER, 'provider-page')}),
    ('## Families in the providers README',
     [(MIXINS, '## See also', '## Families\n\nThe families.\n\n## See also')],
     {(MIXINS, 'provider-readme')}),
    ('a row of the providers README missing',
     [(MIXINS, '| [reader](reader/README.md) | `sgcl/demo/mixin/reader.h` | The provider of '
               '`demo::family::reader`. |\n', '')],
     {(MIXINS, 'provider-readme')}),
    ('a req/ outside core',
     [('docs/sgcl/demo/req/README.md', None,
       FILES['docs/sgcl/core/req/README.md'].replace('[core](../README.md)', '[demo](../README.md)')
                                             .replace('# sgcl::req', '# sgcl::demo::req')
                                             .replace('// namespace sgcl::req', '// namespace sgcl::demo::req')
                                             .replace('](declares.md)', '](../../core/req/declares.md)')
                                             .replace('](equatable.md)', '](../../core/req/equatable.md)'))],
     {('docs/sgcl/demo/req/README.md', 'req-dir')}),
    ('a family\'s page in core\'s req/',
     [('docs/sgcl/core/req/enumerable.md', None,
       FILES['docs/sgcl/core/req/equatable.md'].replace('equatable', 'enumerable'))],
     {('docs/sgcl/core/req/enumerable.md', 'req-dir'), ('docs/sgcl/core/req/enumerable.md', 'removed-form')}),
    ('#### From mixin::reader for demo\'s provider',
     [(FILE, '#### From demo::mixin::reader', '#### From mixin::reader')],
     {(FILE, 'from-group'), (FILE, 'from-missing')}),
    ('#### From sgcl::demo::mixin::reader',
     [(FILE, '#### From demo::mixin::reader', '#### From sgcl::demo::mixin::reader')],
     {(FILE, 'from-group'), (FILE, 'from-missing')}),
    ('a group of a provider the class does not derive',
     [(FILE, '## See also', '#### From mixin::text\n\nThe provider [mixin::text](../../core/mixin/text.md).\n\n'
                            '## See also')],
     {(FILE, 'from-group')}),
    ('a row of the group unlinked',
     [(FILE, '| [read_all](../mixin/reader/read_all.md) | What is left. |', '| `read_all` | What is left. |')],
     {(FILE, 'from-group')}),
    ('a row of the group linking outside the provider',
     [(FILE, '| [read_all](../mixin/reader/read_all.md) | What is left. |',
       '| [read_all](../source/README.md) | What is left. |')],
     {(FILE, 'from-group')}),
    ('a class without its group',
     [(FILE, '#### From demo::mixin::reader\n\nThe provider [demo::mixin::reader](../mixin/reader/README.md) '
             'gives:\n\n| Function | Description |\n|---|---|\n'
             '| [read_all](../mixin/reader/read_all.md) | What is left. |\n\n', '')],
     {(FILE, 'from-missing')}),
    ('a group of a provider a base of detail does not derive',
     [('sgcl/demo/file.h', 'class file final\n    : public mixin::reader<file> {',
       'namespace detail {\ntemplate<class D> class FileBase {\n};\n}\n'
       'class file final\n    : public detail::FileBase<file> {')],
     {(FILE, 'from-group')}),
    ('a group of core\'s provider a base of sgcl::detail does not derive',
     [('sgcl/core/box.h', None, CORE_BOX), TEXT_GROUP],
     {(BOX, 'from-group')}),
    ('a names block without the families line',
     [(FILE, '        using families = sgcl::families<family::reader, family::elements<char>>;\n', '')],
     {(FILE, 'families-line')}),
    ('a names block that misses a tag of the header\'s line',
     [(FILE, 'sgcl::families<family::reader, family::elements<char>>;', 'sgcl::families<family::reader>;')],
     {(FILE, 'families-line')}),
    ('a names block that lists a tag the header\'s line does not',
     [(FILE, 'sgcl::families<family::reader, family::elements<char>>;',
       'sgcl::families<family::reader, family::elements<char>, sgcl::family::text>;')],
     {(FILE, 'families-line')}),
    ('a names block without the alias line',
     [('docs/sgcl/demo/buffer/README.md', '        using families = sgcl::families<family::elements<T>>;\n', '')],
     {('docs/sgcl/demo/buffer/README.md', 'families-line')}),
    ('a value page without logic_error',
     [(SOURCE, 'throws `std::logic_error`', 'throws')],
     {(SOURCE, 'value-page')}),
    ('a value page without the lvalue',
     [(SOURCE, '; an lvalue of a plain object does not compile', '')],
     {(SOURCE, 'value-page')}),
    ('a value page without ## How it works',
     [(SOURCE, '## How it works\n\nThree words and one indirect call per operation.\n\n', '')],
     {(SOURCE, 'value-page')}),
    ('a value page without its families line',
     [(SOURCE, '        using families = sgcl::families<family::reader>;\n', '')],
     {(SOURCE, 'value-page'), (SOURCE, 'families-line')}),
    ('a provider as a parameter, in prose',
     [(FILE, 'A reader of the test.', 'A reader of the test, taken as `const mixin::reader<D>&`.')],
     {(FILE, 'removed-form')}),
    ('a provider as a parameter, in a program',
     [(PROVIDER, 'int main() {\n}', 'template<class Derived>\nvoid f(const Derived& r);\n'
                                    'void g(const sgcl::demo::mixin::reader<Derived>& r);\n\nint main() {\n}')],
     {(PROVIDER, 'removed-form')}),
    ('<Derived>& in prose',
     [(FILE, 'A reader of the test.', 'A reader of the test, `reader<Derived>&`.')],
     {(FILE, 'removed-form')}),
    ('req::declares of a provider, in prose',
     [(TEXT, 'The families line and the contract.', 'The test `req::declares<T, mixin::text>`.')],
     {(TEXT, 'removed-form')}),
    ('req::declares of a provider, in a program',
     [('docs/sgcl/core/req/declares.md', 'sgcl::req::declares<int, sgcl::family::text>',
       'sgcl::req::declares<int, sgcl::mixin::text<int>>')],
     {('docs/sgcl/core/req/declares.md', 'removed-form')}),
    ('detail::Declares, in prose',
     [(TEXT, 'The families line and the contract.', 'The families line and `detail::Declares`.')],
     {(TEXT, 'removed-form')}),
    ('detail::Declares, in a program',
     [('docs/sgcl/core/req/equatable.md', 'sgcl::req::equatable<int>', 'sgcl::detail::Declares<int>')],
     {('docs/sgcl/core/req/equatable.md', 'removed-form'), ('docs/sgcl/core/req/equatable.md', 'detail')}),
    ('mixin::mixin<, in prose',
     [(TEXT, 'The families line and the contract.', 'The families line and `mixin::mixin<D>`.')],
     {(TEXT, 'removed-form')}),
    ('mixin::mixin<, in a program',
     [(PROVIDER, 'int main() {\n}', 'using m = sgcl::mixin::mixin<int>;\n\nint main() {\n}')],
     {(PROVIDER, 'removed-form')}),
    ('a module\'s req::<family>, in prose',
     [(READER, 'The value, `const&`.', 'The value, `const&`, or `demo::req::reader`.')],
     {(READER, 'removed-form')}),
    ('a req::<family> that is no concept, in a program',
     [(ELEMENTS, 'int main() {\n}', 'static_assert(sgcl::req::enumerable<int>);\n\nint main() {\n}')],
     {(ELEMENTS, 'removed-form')}),
    ('a provider with no header, in prose',
     [(READER, 'The value, `const&`.', 'The value, `const&`, as `demo::mixin::closer` does.')],
     {(READER, 'removed-form')}),
    ('a deleted provider, bare, in a program',
     [(ELEMENTS, 'int main() {\n}', 'struct s : sgcl::mixin::error<s> {};\n\nint main() {\n}')],
     {(ELEMENTS, 'removed-form')}),
    ('a quoted include of a header of the tree in a names block',
     [(FILE, '#include <sgcl/demo/file.h>', '#include "sgcl/demo/file.h"')],
     {(FILE, 'include')}),
    ('a quoted remark of a names block naming a header of the tree',
     [(FILE, '// or <sgcl/demo.h>', '// or "sgcl/demo/family.h"')],
     {(FILE, 'include')}),
    ('a quoted include of a header of the tree in a program',
     [(ELEMENTS, 'int main() {\n}', '#include "sgcl/demo/family.h"\nint main() {\n}')],
     {(ELEMENTS, 'include')}),
    ('a (void) cast of a call',
     [(ELEMENTS, 'int main() {\n}', 'int main() {\n    (void)sgcl::demo::flush();\n}')],
     {(ELEMENTS, 'V1')}),
    ('a (void) cast of a [[nodiscard]] call without the mark',
     [(ELEMENTS, 'int main() {\n}', 'int main() {\n    (void)sgcl::demo::verify(3);\n}')],
     {(ELEMENTS, 'V1')}),
    ('the mark on a call that is not [[nodiscard]]',
     [(ELEMENTS, 'int main() {\n}', 'int main() {\n    (void)sgcl::demo::flush();  // nodiscard: dropped\n}')],
     {(ELEMENTS, 'V1')}),
    ('a (void) cast of a call spread over lines, inside a lambda',
     [(ELEMENTS, 'int main() {\n}', 'int main() {\n    auto f = [] { (void)sgcl::demo::flush(\n        ); };\n}')],
     {(ELEMENTS, 'V1')}),
    ('a (void) cast of a parenthesised call',
     [(ELEMENTS, 'int main() {\n}', 'int main() {\n    (void)(sgcl::demo::flush());\n}')],
     {(ELEMENTS, 'V1')}),
    ('a (void) cast of a parenthesised expression with a call in it',
     [(ELEMENTS, 'int main() {\n}', 'int main() {\n    (void)(1 + sgcl::demo::flush());\n}')],
     {(ELEMENTS, 'V1')}),
    ('a (void) cast of a parenthesised close()',
     [(ELEMENTS, 'int main() {\n}', 'int main() {\n    sgcl::demo::sink s;\n    (void)(s.close());\n}')],
     {(ELEMENTS, 'V1')}),
    ('a (void) cast of an expression that holds no call',
     [(ELEMENTS, 'int main() {\n}', 'int main() {\n    int a = 1;\n    (void)(a + 2);\n}')],
     {(ELEMENTS, 'V1')}),
    ('a close() dropped after else',
     [(ELEMENTS, 'int main() {\n}', 'int main() {\n    sgcl::demo::sink s;\n    if (true) {} else s.close();\n}')],
     {(ELEMENTS, 'V2')}),
    ('a close() dropped, the sink declared by its type',
     [(ELEMENTS, 'int main() {\n}', 'int main() {\n    sgcl::demo::sink s;\n    s.close();\n}')],
     {(ELEMENTS, 'V2')}),
    ('a close() dropped, the sink made by a function of the module',
     [(ELEMENTS, 'int main() {\n}', 'int main() {\n    auto s = sgcl::demo::open_sink();\n    s.close();\n}')],
     {(ELEMENTS, 'V2')}),
    ('a close() dropped through a pointer, in a block',
     [(ELEMENTS, 'int main() {\n}', 'int main() {\n    auto s = sgcl::demo::open_sink();\n    auto* p = &s;\n'
                                    '    {\n        p->close();\n    }\n    s.close();\n}')],
     {(ELEMENTS, 'V2')}),
    ('an async_close() dropped',
     [(ELEMENTS, 'int main() {\n}', 'int main() {\n    auto s = sgcl::demo::open_sink();\n    co_await s.async_close();\n}')],
     {(ELEMENTS, 'V2')}),
    ('an async_close().wait() dropped',
     [(ELEMENTS, 'int main() {\n}', 'int main() {\n    auto s = sgcl::demo::open_sink();\n    s.async_close().wait();\n}')],
     {(ELEMENTS, 'V2')}),
]


# Trees the tool passes, each a change of the passing tree: what a page shows through a base of `detail`
VARIANTS = [
    ('words that cite nothing: in small letters, a part of a name, a package that is no number',
     [(FILE, 'A reader of the test.', 'A reader of the test: by design 12 rules, `WEB_DESIGN`, `x.agent/`, a package '
                                      'manager\'s package of 12 files.')]),
    ('a citation on the page of how pages are written, which is no page for the library\'s user',
     [('docs/STYLE.md', None, '# How a page is written\n\nOne form (DESIGN 12).\n')]),
    ('a quoted include of a header the build of the program makes, no file of the tree',
     [(ELEMENTS, 'int main() {\n}', '#include "site_files.h"\nint main() {\n}')]),
    ('the provider through a base of detail',
     [('sgcl/demo/file.h', 'class file final\n    : public mixin::reader<file> {',
       'namespace detail {\ntemplate<class D> class FileBase\n    : public mixin::reader<D> {\n};\n}\n'
       'class file final\n    : public detail::FileBase<file> {')]),
    ('the provider through an alias of detail, decided at instantiation',
     [('sgcl/demo/file.h', 'class file final\n    : public mixin::reader<file> {',
       'namespace detail {\ntemplate<class D> struct FileBaseOf { using type = mixin::reader<D>; };\n'
       'template<class D> using FileBase = typename FileBaseOf<D>::type;\n}\n'
       'class file final\n    : public detail::FileBase<file> {')]),
    ('core\'s provider through a base of sgcl::detail',
     [('sgcl/core/box.h', None, CORE_BOX.replace('class BoxBase {', 'class BoxBase\n    : public mixin::text<D> {')),
      TEXT_GROUP]),
    ('a (void) before a [[nodiscard]] call with its mark, a variable cast, a call written plainly',
     [(ELEMENTS, 'int main() {\n}', 'int main() {\n    (void)sgcl::demo::verify(3);  // nodiscard: the demo drops the answer\n'
                                    '    int unused = 0;\n    (void)unused;\n    sgcl::demo::flush();\n}')]),
    ('a variable cast in parentheses, and typeid(void), which is no cast',
     [(ELEMENTS, 'int main() {\n}', 'int main() {\n    int unused = 0;\n    (void)(unused);\n'
                                    '    bool same = typeid(int) == typeid(void);\n    (void)same;\n}')]),
    ('a (void) in a string, a comment and a fragment of prose',
     [(ELEMENTS, 'int main() {\n}', 'int main() {\n    const char* text = "(void)sgcl::demo::flush();";  // (void)f();\n}'),
      (ELEMENTS, 'Elements with their owner.', 'Elements with their owner, never `(void)f()`.')]),
    ('closes that are checked, or return nothing, or are no sink of the headers',
     [(ELEMENTS, 'int main() {\n}',
       'struct session {\n    void close() {}\n};\n\nint main() {\n'
       '    sgcl::demo::sink s;\n'
       '    if (auto done = s.close(); !done) println("{}", done.error().message());\n'
       '    println("{}", s.close().has_value());\n'
       '    auto r = s.close();\n'
       '    sgcl::demo::lamp l;\n    l.close();\n'
       '    session own;\n    own.close();\n'
       '    auto unknown = make();\n    unknown.close();\n'
       '    sgcl::demo::sink t;\n    t.write();\n}')]),
    ('the baseline excuses V1 and V2 of a page; a row of a clean page is a note',
     [(ELEMENTS, 'int main() {\n}', 'int main() {\n    (void)sgcl::demo::flush();\n    sgcl::demo::sink s;\n    s.close();\n}'),
      ('tools/lint_docs_baseline.txt', None,
       '# a comment\nV1\tdocs/sgcl/demo/family/elements.md\nV2\tdocs/sgcl/demo/family/elements.md\n'
       'V1\tdocs/sgcl/demo/family/reader.md\n')]),
]


# A page of docs/ outside docs/sgcl and docs/tools (package 1084): the engine's account in prose, read by its path
# as no reference page, given to the tool by name (the run of the whole tree reads docs/sgcl and docs/tools alone).
# The passing page has sections of its own (`## Memory`), no breadcrumb, a program; each mistake is made in a copy.
PROSE = 'docs/garbage_collector/engine.md'
PROSE_PAGE = f'''\
# How the engine works

The engine in prose, one page of several: what a cycle does, what [a file](../sgcl/demo/file/README.md) of the demo
holds while it runs.

## How it works

A cycle flips the epoch, scans the stacks and sweeps.

{CPP}
#include <sgcl/core.h>

int main() {{
}}
{END}

## Memory

| Part | What it keeps |
|---|---|
| The heap | The pages. |
'''
PROSE_MISTAKES = [
    ('a breadcrumb on a page in prose',
     [(PROSE, '# How the engine works', '[sgcl](../sgcl/README.md) › engine\n\n# How the engine works')],
     {(PROSE, 'prose-page')}),
    ('a section of a reference page on a page in prose', [(PROSE, '## Memory', '## Member functions')],
     {(PROSE, 'prose-page')}),
    ('two titles on a page in prose', [(PROSE, '## Memory', '# Memory')], {(PROSE, 'prose-page')}),
    ('a (void) cast in a program of a page in prose',
     [(PROSE, 'int main() {\n}', 'int main() {\n    (void)sgcl::demo::flush();\n}')], {(PROSE, 'V1')}),
    ('a table whose header row is not capitalised on a page in prose', [(PROSE, '| Part |', '| part |')],
     {(PROSE, 'table')}),
    ('a citation on a page in prose', [(PROSE, 'sweeps.', 'sweeps (DESIGN 12).')], {(PROSE, 'private-reference')}),
    ('a fragment on a page in prose',
     [(PROSE, '| The heap | The pages. |\n', f'| The heap | The pages. |\n\n{CPP}\nsgcl::demo::sink s;\ns.flush();\n{END}\n')],
     {(PROSE, 'fragment')}),
]


# ---------------------------------------------------------------------------------------------------------------

def write_tree(root, edits=()):
    files = dict(FILES)
    for path, old, new in edits:
        if old is None:
            files[path] = new
            continue
        text = files[path]
        if text.count(old) != 1:
            raise SystemExit(f'lint_docs_test: the edit of {path} does not stand once: {old[:60]!r}')
        files[path] = text.replace(old, new)
    for path, text in files.items():
        if text is None:
            continue
        full = os.path.join(root, path)
        os.makedirs(os.path.dirname(full), exist_ok=True)
        with open(full, 'w', encoding='utf-8') as f:
            f.write(text)


def run_tool(tool, root, extra=()):
    """The tool copied into the tree's tools/, so that a version without --root reads this tree too."""
    copy = os.path.join(root, 'tools', 'lint_docs.py')
    os.makedirs(os.path.dirname(copy), exist_ok=True)
    shutil.copyfile(tool, copy)
    # the form of an include line, which the tool imports from beside itself (DESIGN 1024)
    helper = os.path.join(os.path.dirname(tool), 'include_spelling.py')
    if os.path.isfile(helper):
        shutil.copyfile(helper, os.path.join(root, 'tools', 'include_spelling.py'))
    args = [sys.executable, '-I', copy, *extra]
    r = subprocess.run(args, cwd=root, capture_output=True, text=True, timeout=120)
    found = set()
    for line in r.stdout.splitlines():
        m = re.match(r'(\S+?):\d+: ([\w-]+): ', line)
        if m:
            found.add((m.group(1), m.group(2)))
    return r.returncode, found, r.stdout, r.stderr


def main(argv):
    args = argv[1:]
    tool, keep = os.path.join(TREE, 'tools', 'lint_docs.py'), None
    while args:
        a = args.pop(0)
        if a == '--tool' and args:
            tool = os.path.abspath(args.pop(0))
        elif a == '--keep' and args:
            keep = os.path.abspath(args.pop(0))
        else:
            print(__doc__)
            return 2
    base = keep or tempfile.mkdtemp(prefix='lint_docs_test.')
    failures = []
    try:
        root = os.path.join(base, 'passing')
        write_tree(root)
        rc, found, out, err = run_tool(tool, root)
        if rc != 0 or found:
            failures.append(f'the passing tree: status {rc}, findings:\n{out}{err}')
        for k, (name, edits, expected) in enumerate(MISTAKES):
            root = os.path.join(base, f'mistake_{k:02d}')
            write_tree(root, edits)
            rc, found, out, err = run_tool(tool, root)
            if found != expected or rc != 1:
                missing = sorted(expected - found)
                extra = sorted(found - expected)
                failures.append(f'{name}: status {rc}; missing {missing}; extra {extra}' +
                                (f'\n{err.strip()[-400:]}' if err.strip() else ''))
        for k, (name, edits) in enumerate(VARIANTS):
            root = os.path.join(base, f'variant_{k:02d}')
            write_tree(root, edits)
            rc, found, out, err = run_tool(tool, root)
            if rc != 0 or found:
                failures.append(f'{name}: status {rc}, findings:\n{out}{err}')
        # a page in prose (package 1084): the passing page alone gives nothing, each mistake its rule; the run of the
        # whole tree does not read it
        root = os.path.join(base, 'prose')
        write_tree(root, [(PROSE, None, PROSE_PAGE)])
        rc, found, out, err = run_tool(tool, root, [os.path.join(root, PROSE)])
        if rc != 0 or found:
            failures.append(f'the page in prose: status {rc}, findings:\n{out}{err}')
        rc, found, out, err = run_tool(tool, root)
        if rc != 0 or found:
            failures.append(f'the whole tree beside a page in prose: status {rc}, findings:\n{out}{err}')
        for k, (name, edits, expected) in enumerate(PROSE_MISTAKES):
            root = os.path.join(base, f'prose_{k:02d}')
            write_tree(root, [(PROSE, None, PROSE_PAGE)] + edits)
            rc, found, out, err = run_tool(tool, root, [os.path.join(root, PROSE)])
            if found != expected or rc != 1:
                failures.append(f'{name}: status {rc}; missing {sorted(expected - found)}; extra {sorted(found - expected)}'
                                + (f'\n{err.strip()[-400:]}' if err.strip() else ''))
        # --update-baseline freezes the V1 and V2 findings of the tree as one row a page and code; the next run passes
        root = os.path.join(base, 'baseline')
        write_tree(root, [(ELEMENTS, 'int main() {\n}',
                           'int main() {\n    (void)sgcl::demo::flush();\n    sgcl::demo::sink s;\n    s.close();\n}')])
        rc, found, out, err = run_tool(tool, root, ['--update-baseline'])
        rows = []
        if os.path.exists(os.path.join(root, 'tools', 'lint_docs_baseline.txt')):
            with open(os.path.join(root, 'tools', 'lint_docs_baseline.txt'), encoding='utf-8') as f:
                rows = [l.rstrip('\n') for l in f if not l.startswith('#')]
        if rc != 0 or rows != [f'V1\t{ELEMENTS}', f'V2\t{ELEMENTS}']:
            failures.append(f'--update-baseline: status {rc}, rows {rows}\n{out}{err}')
        rc, found, out, err = run_tool(tool, root)
        if rc != 0 or found:
            failures.append(f'the tree with its baseline: status {rc}, findings:\n{out}{err}')
        rc, found, out, err = run_tool(tool, root, ['docs/sgcl/demo/family/elements.md', '--update-baseline'])
        if rc != 2:
            failures.append(f'--update-baseline with a page: status {rc}, 2 expected')
        root = os.path.join(base, 'no_headers')
        write_tree(root)
        shutil.rmtree(os.path.join(root, 'sgcl'))
        rc, found, out, err = run_tool(tool, root)
        if rc != 2:
            failures.append(f'a tree without sgcl/: status {rc}, 2 expected')
    finally:
        if not keep:
            shutil.rmtree(base, ignore_errors=True)
    for f in failures:
        print('FAIL:', f)
    print(f'lint_docs_test: 1 passing tree, {len(VARIANTS)} passing variants, {len(MISTAKES)} mistakes, '
          f'1 page in prose and {len(PROSE_MISTAKES)} of its mistakes, 1 tree with a baseline, 1 tree without headers; '
          f'{len(failures)} failures')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
