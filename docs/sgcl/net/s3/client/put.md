[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::put, async_put

```cpp
expected<object_info, error> put(const string& bucket, const string& key,                            // (1)
                                 span<const byte> data, const put_options& o = {}) const;
expected<object_info, error> put(const string& bucket, const string& key, string_view text,          // (2)
                                 const put_options& o = {}) const;
expected<object_info, error> put(const string& bucket, const string& key, const io::reader& body,    // (3)
                                 optional<uint64_t> length, const put_options& o = {}) const;
async::task<expected<object_info, error>> async_put(string bucket, string key,                       // (4)
                                                    slice<const byte> data,
                                                    put_options o = {}) const noexcept;
template<class T>
    requires req::declares<T, family::text> && requires(const T& t) { slice<const byte>(t); }
async::task<expected<object_info, error>> async_put(string bucket, string key, const T& text,        // (5)
                                                    put_options o = {}) const noexcept;
template<class B, class E>
    requires req::declares<B, family::text> && requires(const B& t) { slice<const byte>(t); }
async::task<expected<object_info, error>> async_put(string bucket, string key,                       // (6)
                                                    const expected<B, E>& text,
                                                    put_options o = {}) const;
async::task<expected<object_info, error>> async_put(string bucket, string key, string_view text,     // (7)
                                                    put_options o = {}) const noexcept;
async::task<expected<object_info, error>> async_put(string bucket, string key, io::reader body,      // (8)
                                                    optional<uint64_t> length,
                                                    put_options o = {}) const noexcept;
```

An object written (PutObject).

- (1–2), (4–7) Bytes or text in memory, one request with its [checksum](../checksum.md); a body past `part_size` goes
  in parts, each a piece of the body, no copy.
- (1) Bytes in any contiguous memory, read where they lie: a buffer on the stack, a `vector<byte>`, an
  `array<byte, N>`, a slice of bytes. (2) The text as a [string_view](../../../core/aliases.md), which every text
  converts to: a string or a piece of one (of `substr`, `trim` or `split`), a `std::string`, a `std::string_view`, a
  literal or another array of `char`, a `char*` or a `const char*`, each read to its NUL as std reads it; a text built
  per call, a document's node, gives its `.as_string()` at the call. Its bytes are sent. No kind converts to both
  forms, so every call has one. Both copy the body once into a buffer of the call, which every attempt sends.
- (4) The bytes as a [slice](../../../core/slice/README.md) with its owner — a slice, a `vector<byte>` —, held by the
  task until it ends and sent as they are, every attempt, with no copy: the caller may drop its own handle at once.
  (5) A text of the family [text](../../../core/family/text.md) with bytes of its own — a string, a piece of one, a
  class of the program with a view — taken by its slice: a string's or a piece's own, held with no copy; one the
  class's provider derives copies the text at the call. (6) An [expected](../../../core/expected/README.md) of such a
  text, passed whole (`s3.async_put(bucket, key, io::read_text(p))`), taken as its value: kept as (5) keeps it, with
  no `*` at the call; without a value, `bad_expected_access<E>` with the error's message, at the call, before a task
  is made; an expected of a `std::string` goes to (7), as its value does. (7) Every other text — a literal, a
  `std::string`, a `std::string_view`, a `char*` — read as a view and copied into a string before the task starts; a
  text built per call gives its `.as_string()` at the call, which (5) takes.
- (3), (8) A stream: of a known length up to `part_size` one request, its checksum in aws-chunked's trailer (unsigned
  chunks over HTTPS, signed over plain HTTP; with no checksum, UNSIGNED-PAYLOAD over HTTPS and aws-chunked
  over plain HTTP); of an unknown length, or past `part_size`, a multipart upload with `concurrency` parts in flight,
  each part's bytes owned by its task, aborted on a failure. A part's buffer grows with what the stream gives (64 KB,
  then twice what came, up to `part_size`; after a whole part the next is whole once its first bytes come), so a
  stream of a few bytes, or the read that finds the end after whole parts, does not take a part of `part_size`.

`put` waits on the calling thread; a task awaits `async_put`.

## How it works

What a put of bytes or text holds in memory, beside the request's fields: the synchronous forms (1–2) copy the body
once into a buffer of the call, since the caller's memory is lent for the call alone, and send that buffer: the body
twice at the peak, the caller's and the call's. The task forms (4–6) hold the slice with its owner and send it as it
is: the body once. A retry sends what the put holds and copies nothing more, in every form. Bytes a program already
holds in an owner — a `vector<byte>`, a string, a slice — go from a thread without a copy through the task form
awaited there: `s3.async_put(bucket, key, bytes).wait()`. The synchronous copy stays because the HTTP client carries a
request's body as a slice with its owner through its connection pool, which has no path for memory lent as a span;
lifting it takes such a path through the HTTP client and its pool.

Measured on 2026-11-06 under a load of 29 (the module's benchmark, a put of 16 MiB to the module's server in another
process, the client's peak memory): 46 ms and 56 MB in a task (4), 47 ms and 92 MB on a thread (1).

## Parameters

| Parameter | Description |
|---|---|
| `bucket` | the bucket |
| `key` | the key |
| `data` | the bytes: (1) read for the call, (4) held with their owner until the task ends |
| `text` | the text: (2) and (7) read as a view, (5) held by its slice, (6) an expected of such a text, its value held as (5) holds it |
| `body` | the stream |
| `length` | its length; none: unknown |
| `o` | the fields stored, a condition, the encryption, the parts ([put_options](../put_options.md)) |

## Return value

What the service answered: the ETag, the version ([object_info](../object_info.md)); `PreconditionFailed`, `EntityTooLarge`, the [error](../error/README.md).

After [close](close.md), an [error](../error/README.md) whose transport error is `io::errc::closed`, before any
request is sent.

## Complexity

Linear in the body; one request, or one for each part and two more.

## Exceptions

- (1–3) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (4–5), (7–8) None.
- (6) `bad_expected_access<E>` with the error's message when `text` holds no value, at the call, before a task is
  made.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    net::s3::server_options so;
    so.keys.push_back({"demo", "demo-secret", {}, true});
    net::s3::server store(net::s3::storage::memory(), so);
    net::http::test_server srv(store.handler());
    net::s3::client s3(srv.url(), {.credentials = {"demo", "demo-secret"}});
    s3.create_bucket("photos").value();
    auto w = s3.put("photos", "a.txt", "hello").value();
    println("{} {}", w.size, w.etag);
}
```

Output:

```text
5 5d41402abc4b2a76b9719d911017c592
```

Bytes the program holds in a vector, sent from a thread with no copy:

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    net::s3::server_options so;
    so.keys.push_back({"demo", "demo-secret", {}, true});
    net::s3::server store(net::s3::storage::memory(), so);
    net::http::test_server srv(store.handler());
    net::s3::client s3(srv.url(), {.credentials = {"demo", "demo-secret"}});
    s3.create_bucket("photos").value();
    vector<byte> bytes(1 << 20, byte('x'));
    auto w = s3.async_put("photos", "big.bin", bytes).wait().value();  // held by the task, not copied
    println("{} {}", w.size, s3.get("photos", "big.bin")->bytes()->size());
}
```

Output:

```text
1048576 1048576
```

## See also

- [upload](upload.md), [put_options](../put_options.md)
- [client](README.md)
