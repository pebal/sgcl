[sgcl](../../README.md) › [core](../README.md) › [family](README.md)

# sgcl::family::error

```cpp
#include <sgcl/core/family.h>   // or <sgcl/core.h>

namespace sgcl::family {
    struct error;  // the error of a failed operation, the E of an expected<T, E>: message()
}
```

The error of a failed operation of the library, the `E` of its [expected](../expected/README.md)`<T, E>`: its
`message()` says what failed in words, the text an uncaught [bad_expected_access](../bad_expected_access/README.md)`<E>`
and a log show; `code()`, `offset()` and the rest are each member's own, because the codes are of different
types — an `errc` of each module, a `grpc::code`, a string of OAuth's or of S3's. Every public error type of the
library declares it, in core [number_error](../number_error/README.md), [duration_error](../duration_error/README.md)
and [mapper_error](../mapper_error/README.md); a program's own error joins with the same line;
[slog](../../slog/README.md) writes any of them as a value of a record, as the text of its `message()`. The family
is static: an error is read where it is returned, through its own type, and nothing keeps one of an erased type
([the families](README.md)).

## Contract

What a function over `const req::declares<family::error> auto&` may call:

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `message()` | `message() const` | What failed, in words; the contract asks for the call alone, and every member of the library returns a `string` | Always | The member's own: it builds the text, on the failure path |

The contract asks for no `noexcept`. The comparison of a member is its own: the defaulted `==` of `number_error`
compares its fields, an error without an `==` has none, and no two errors of different types compare.

## Implications

None. The family has no kind, implies nothing and is implied by nothing.

## Provider

None. What its members share is the meaning of the name, not code under it: each member gives its own
`message()`.

## Value

None. The family is static: an error is read where its `expected` is, through its own type, and a program that
keeps errors of several types keeps their texts (DESIGN 786).

## The form of a function

A function that takes any error is written `void report(const req::declares<family::error> auto& e)` and calls
`e.message()`; a sink or a coroutine takes it by value. What a template of the library asks of any `E` stays
structural: the `what()` of `bad_expected_access<E>`, the text of a failure in
[async::pool](../../async/pool/README.md) and [async::supervisor](../../async/supervisor/README.md), and
[sim::run](../../sim/run.md)'s ask for `message()` alone, and give a text of their own without it; the program's
errors take part there without the declaration. A test checks membership with
`static_assert(req::declares<number_error, family::error>)` and its negation for a type outside,
`static_assert(!req::declares<std::error_code, family::error>)`.

## A class of the program

A class joins with the line `using families = sgcl::families<family::error>;` after its first `public:` and a
`message()`. A type the program cannot change joins through one specialization,
`template<> struct sgcl::family_traits<Vendor> { using families = sgcl::families<family::error>; };`, the one
place that knows its spelling, and a class derived from a member finds the member's line.

## Satisfied by

- [number_error](../number_error/README.md), [duration_error](../duration_error/README.md),
  [mapper_error](../mapper_error/README.md);
- `io::error`, `concurrent::error`, `time::error`, `encoding::error`, `crypto::error`, `compress::error`,
  `codec::error`, `office::error`;
- `async::timed_out`, `async::stopped`, `async::circuit_open`, `async::rate_error`, `async::pool_error`,
  `async::supervisor_error`;
- `math::error`, `math::cycle_error`, `math::parse_error`;
- `txt::catalog_error`, `txt::stencil_error`, `txt::regex_error`, `txt::message_error`, `txt::transform_error`,
  `txt::patch_error`, `txt::code_error`, `txt::selector_error`, `txt::css_token_error`, `txt::number_parse_error`,
  `txt::decode_error`, `txt::idna::failure`;
- `net::grpc::error`, `net::oauth2::error`, `net::s3::error`;
- `sim::failure`;
- a class of the program's with `using families = sgcl::families<family::error>;` and a `message()`, a type the
  program cannot change through a specialization of `family_traits`, and a class derived from a member.

Not by `int`, `string`, `std::string`, `std::error_code` or `std::runtime_error`; nor by
[bad_expected_access](../bad_expected_access/README.md)`<E>` or `expected<T, E>`, which hold an error and are none;
nor by a class of the program's with `message()` alone and no declaration, nor by a class that declares the family
without a `message()`. Nor by `net::jsonrpc::error`, the error object a method of a JSON-RPC service answers
with (a call that fails gives an `io::error`), nor by `txt::html_parse_error` and `txt::css_parse_error`, the
records of a parse that goes on, which are the `E` of no `expected`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <string>

using namespace sgcl;

// A message() of its own, no more: not an error of the library
struct plain {
    string message() const {
        return "plain";
    }
};

// The same, declared a member of the family in one line
struct declared {
    using families = sgcl::families<family::error>;

    string message() const {
        return "declared";
    }
};

// A type the program cannot change, declared from outside
struct vendor {
    std::string message() const {
        return "vendor";
    }
};

template<>
struct sgcl::family_traits<vendor> {
    using families = sgcl::families<family::error>;
};

int main() {
    println("{} {} {}", req::declares<number_error, family::error>,
            req::declares<io::error, family::error>, req::declares<const declared&, family::error>);
    println("{} {} {}", req::declares<plain, family::error>, req::declares<vendor, family::error>,
            req::declares<std::error_code, family::error>);
    println("{}", req::declares<bad_expected_access<number_error>, family::error>);
}
```

Output:

```text
true true true
false true false
false
```

## See also

- [The families](README.md)
- [expected](../expected/README.md): the result an error is given in
- [req::declares](../req/declares.md)
