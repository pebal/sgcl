[sgcl](../../../README.md) › [net](../../README.md) › [mixin](../README.md)

# sgcl::net::mixin::message_body\<D\>

```cpp
#include <sgcl/net/mixin/message_body.h>   // or <sgcl/net/http.h>, <sgcl/net/s3.h>

namespace sgcl::net::mixin {
    template<class D>
    class message_body;
}
```

`sgcl::net::mixin::message_body<D>` is the provider of the messages received with a body: a request that came to a
server, a response that came to a client, an object read from a bucket. The class has what is its own —
`body()`, the body as an [io::reader](../../../io/reader/README.md), and `async_bytes()` and `async_text()`, the body
whole for a task, with its own bounds and errors — and the provider gives the forms for a thread,
[bytes](bytes.md) and [text](text.md), each the `async_` form waited for. It is what Go writes as
`io.ReadAll(resp.Body)` for each of them.

The class declares [family::message_body](../../family/message_body.md) in its own `families` line; the provider
declares nothing. [http::request](../../http/request/README.md), [http::response](../../http/response/README.md) and
[s3::object](../../s3/object/README.md) derive it.

## Rules

- `D` names itself as the argument (`class response : public net::mixin::message_body<response>`), declares
  [family::message_body](../../family/message_body.md) in its own line and has `async_bytes()` and `async_text()`,
  which the provider waits for.
- The result is the `async_` form's, computed at the call: `expected<vector<byte>, E>` and `expected<string, E>`,
  `E` the error of the member's module ([io::error](../../../io/error/README.md) for HTTP,
  [s3::error](../../s3/error/README.md) for S3). `bytes()` and `text()` are member templates over `D`, so that the
  result is worked out where `D` is complete: a call is written as any other, while a pointer to the member names
  its argument, `&D::template bytes<D>`.
- `bytes()` and `text()` block the calling thread while the reading runs on the scheduler: for a thread of the
  program's, never a worker (a handler of a server), which would wait for itself. A task writes
  `co_await m.async_text()`.
- The provider has no state and nothing virtual; its default constructor is public, its copy constructor and
  assignment protected, so that nothing takes it by value.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The message that derives the provider and names itself as the argument. It declares [family::message_body](../../family/message_body.md) in its own line and has `async_bytes()` and `async_text()`. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | public and default; the copy constructor and the assignment protected |

#### Reading the body

| Function | Description |
|---|---|
| [bytes](bytes.md) | the whole body as bytes, on the calling thread |
| [text](text.md) | the whole body as text, on the calling thread |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

// A message of the program whose body is already here: body and the two
// async_ forms; bytes and text come from the provider, which waits for them
class note
: public net::mixin::message_body<note> {
public:
    using families = sgcl::families<net::family::message_body>;

    explicit note(const string& body) : _body(body) {}

    io::reader body() const {
        return io::buffer(_body);
    }

    async::task<expected<vector<byte>, io::error>> async_bytes() const {
        co_return body().read_all();
    }

    async::task<expected<string, io::error>> async_text() const {
        co_return body().read_all_text();
    }

private:
    string _body;
};

int main() {
    note list("milk\nbread\n");
    print("{}", list.text().value().to_upper());
    println("{}", list.bytes().value().size());
}
```

Output:

```text
MILK
BREAD
11
```

## See also

- [family::message_body](../../family/message_body.md): what `D` declares and has, and what a function over any member takes
- [req::declares](../../../core/req/declares.md): how a function takes a member and a test checks one
- [http::request](../../http/request/README.md), [http::response](../../http/response/README.md),
  [s3::object](../../s3/object/README.md): the members
- [the mixins of net](../README.md)
