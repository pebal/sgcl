[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::upload_part, async_upload_part

```cpp
expected<string, error> upload_part(const string& bucket, const string& key,                            // (1)
                                    const string& upload_id, int number, const io::reader& body,
                                    uint64_t length) const;
expected<string, error> upload_part(const string& bucket, const string& key,                            // (2)
                                    const string& upload_id, int number,
                                    span<const byte> data) const;
expected<string, error> upload_part(const string& bucket, const string& key,                            // (3)
                                    const string& upload_id, int number, string_view text) const;
async::task<expected<string, error>> async_upload_part(string bucket, string key, string upload_id,     // (4)
                                                       int number, io::reader body,
                                                       uint64_t length) const noexcept;
async::task<expected<string, error>> async_upload_part(string bucket, string key, string upload_id,     // (5)
                                                       int number,
                                                       slice<const byte> data) const noexcept;
template<class T>
    requires req::declares<T, family::text> && requires(const T& t) { slice<const byte>(t); }
async::task<expected<string, error>> async_upload_part(string bucket, string key, string upload_id,     // (6)
                                                       int number, const T& text) const noexcept;
template<class B, class E>
    requires req::declares<B, family::text> && requires(const B& t) { slice<const byte>(t); }
async::task<expected<string, error>> async_upload_part(string bucket, string key, string upload_id,     // (7)
                                                       int number,
                                                       const expected<B, E>& text) const;
async::task<expected<string, error>> async_upload_part(string bucket, string key, string upload_id,     // (8)
                                                       int number, string_view text) const noexcept;
```

A part of an upload sent (UploadPart): 1 to 10000, every one but the last at least 5 MB.

- (1), (4) A stream of its length.
- (2–3), (5–8) Bytes or text in memory, with their checksum, in the forms of [put](put.md) and at its costs.
- (2) Bytes in any contiguous memory, read where they lie; (3) the text as a
  [string_view](../../../core/aliases.md), which every text converts to: a string or a piece of one, a
  `std::string`, a `std::string_view`, a literal or another array of `char`, a `char*` or a `const char*`, each read
  to its NUL as std reads it; a text built per call, a document's node, gives its `.as_string()` at the call. Its
  bytes are sent. No kind converts to both (2) and (3), so every call has one. Both copy the part once into a buffer
  of the call, which every attempt sends.
- (5) The bytes as a [slice](../../../core/slice/README.md) with its owner (a slice, a `vector<byte>`), held by the
  task until it ends and sent as they are, every attempt, with no copy. (6) A text of the family
  [text](../../../core/family/text.md) with bytes of its own — a string, a piece of one, a class of the program with a
  view — taken by its slice: a string's or a piece's own, held with no copy; one the class's provider derives copies
  the text at the call. (7) An [expected](../../../core/expected/README.md) of such a text, passed whole
  (`s3.async_upload_part(bucket, key, id, number, io::read_text(p))`), taken as its value: kept as (6) keeps it, with
  no `*` at the call; without a value, `bad_expected_access<E>` with the error's message, at the call, before a task
  is made; an expected of a `std::string` goes to (8), as its value does. (8) Every other text read as a view and
  copied into a string before the task starts.

`upload_part` waits on the calling thread; a task awaits `async_upload_part`.

## How it works

As a [put](put.md)'s: the synchronous forms (2–3) hold the part twice at the peak, the caller's and the call's copy;
the task forms (5–7) hold it once, the caller's own; a retry copies nothing more. A part a program holds in an owner
goes from a thread without a copy through the task form awaited there,
`s3.async_upload_part(bucket, key, id, number, bytes).wait()`.

## Parameters

| Parameter | Description |
|---|---|
| `bucket` | the bucket |
| `key` | the key |
| `upload_id` | the upload |
| `number` | the part's number |
| `body` | the stream |
| `length` | its length |
| `data` | the bytes: (2) read for the call, (5) held with their owner until the task ends |
| `text` | the text: (3) and (8) read as a view, (6) held by its slice, (7) an expected of such a text, its value held as (6) holds it |

## Return value

The part's ETag, for [complete_multipart](complete_multipart.md); `NoSuchUpload`, `OperationAborted` while a complete of the upload runs, the [error](../error/README.md).

After [close](close.md), an [error](../error/README.md) whose transport error is `io::errc::closed`, before any
request is sent.

## Complexity

One request; linear in the part.

## Exceptions

- (1–3) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (4–6), (8) None.
- (7) `bad_expected_access<E>` with the error's message when `text` holds no value, at the call, before a task is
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
    auto id = s3.create_multipart("photos", "big.bin").value();
    auto etag = s3.upload_part("photos", "big.bin", id, 1, "hello").value();
    println("{}", etag);
}
```

Output:

```text
5d41402abc4b2a76b9719d911017c592
```

## See also

- [complete_multipart](complete_multipart.md)
- [client](README.md)
