# SGCL

A C++20 application platform: a standard library in the scope of Go's and Qt's, one compiled library, with no dependency
beyond the standard library, and a concurrent collector that never stops the program.

- **One library, from TLS 1.3 to image codecs.** HTTP/2, SSH, SMTP, JSON, zstd, JPEG, Unicode, big numbers and time
  zones, each written from its specification and tested against the reference implementation, all under
  `sgcl::` and in one style.
- **Coroutines, channels and select, as in Go.** A call that waits blocks a thread or, as `async_x`, suspends a
  task; tasks run on a pool of workers and wait without holding a thread.
- **Managed objects shared without thinking about lifetimes.** Strings, containers, buffers and handles live as
  long as something reaches them, across threads, tasks and closures, cycles included. The
  [collector](docs/garbage_collector/README.md) runs beside the program with no stop-the-world phase, and an
  allocation costs 2.8 ns where malloc costs 17 (Apple M2 Ultra).

## Examples

### An HTTPS server with its certificates from Let's Encrypt, stopped gracefully by Ctrl-C

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/acme.h>
#include <sgcl/net/http.h>
#include <csignal>

using namespace sgcl;

int main() {
    net::acme::manager certificates({"example.com"}, {.cache = "certs", .accept_terms = true});
    net::http::server srv;
    srv.route("GET /", [](net::http::request req, net::http::response_writer w) {
        w.write("hello over " + req.proto() + "\n");
    });
    srv.route("GET /hello/{name}", [](net::http::request req, net::http::response_writer w) {
        w.write("hello, " + req.path_value("name") + "\n");
    });
    async::go([stop = async::signals({SIGINT, SIGTERM}), srv]() -> async::task<> {
        co_await stop.receive();
        co_await srv.async_shutdown();  // the requests in flight finish, then serve_tls returns
    });
    println(srv.serve_tls(":443", certificates.tls_config()).error().message());
}
```

### An SFTP server of a directory, behind a password, and a client of it

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/sftp.h>
#include <sgcl/net/ssh.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ssh::server srv;
    srv.host_keys = {net::ssh::private_key::generate()};
    srv.check_password = [](const string& user, string_view password) {
        return user == "ann" && password == "secret";
    };
    srv.handle([](net::ssh::server_session s) {
        if (s.subsystem() == "sftp") {
            net::sftp::serve(s, ".");  // this directory is the client's "/"
        }
    });
    net::listener l = net::tcp::listen("127.0.0.1:2222");
    async::go(srv.async_serve(l));

    // the server's key was made just now, so the client does not check it
    net::sftp::client fs = net::sftp::client::connect(
        "127.0.0.1:2222", {.user = "ann", .password = "secret", .insecure_ignore_host_key = true});
    fs.write_file("/hello.txt", "uploaded over SFTP");
    println(io::read_text("hello.txt").value());
    srv.close();
}
```

Output:

```text
uploaded over SFTP
```

### Three requests at once, gathered with select and a timeout

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

async::task<> fetch(string url, async::channel<string> results) {
    net::http::client web;
    net::http::response res = co_await web.async_get(url);
    co_await results.send(co_await res.async_text());
}

// the handler of a local server: /300ms answers after 300 ms
async::task<> slow(net::http::request req, net::http::response_writer w) {
    co_await async::sleep(duration::parse(req.path_value("wait")));
    w.write("waited " + req.path_value("wait"));
}

int main() {
    net::http::server srv;
    srv.route("GET /{wait}", slow);
    net::listener l = net::tcp::listen("127.0.0.1:0");
    async::go(srv.async_serve(l));
    string base = string::concat("http://", l.local_endpoint().to_string(), "/");

    async::channel<string> results;
    for (auto wait : {"300ms", "10ms", "5s"}) {
        async::go(fetch(base + wait, results));
    }
    for ([[maybe_unused]] int i : range(3)) {
        size_t served = async::select(
            results.on_receive([](string text) { println(text); }),
            async::timeout(1s, [] { println("timed out"); })).wait();
        if (served == 1) {
            break;
        }
    }
}
```

Output:

```text
waited 10ms
waited 300ms
timed out
```

### One struct as JSON, YAML, CBOR and protobuf

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct service {
    string host;
    int32_t port = 0;
    vector<string> tags;

    void describe(field_list& f) {
        f.add("host", host).number(1);
        f.add("port", port).number(2);
        f.add("tags", tags).number(3);
    }
};

int main() {
    service s{"example.com", 443, {"web", "eu"}};
    println(encoding::json::stringify(s).value());
    print(encoding::yaml::from_json(encoding::json::from(s)).to_string());
    println(encoding::cbor::parse(encoding::cbor::encode(s)).value().to_string());
    vector<byte> wire = encoding::protobuf::encode(s);
    service back = encoding::protobuf::decode<service>(wire);
    println("{} bytes of protobuf, back as {}:{}", wire.size(), back.host, back.port);
}
```

Output:

```text
{"host":"example.com","port":443,"tags":["web","eu"]}
host: example.com
port: 443
tags:
  - web
  - eu
{1: "example.com", 2: 443, 3: ["web", "eu"]}
25 bytes of protobuf, back as example.com:443
```

### A photo decoded at a quarter of its size, and a boarding pass as a PDF417 barcode

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::image photo(4000, 3000, codec::pixel_format::rgb8);  // 12 megapixels, made here
    photo.save("photo.jpg");
    // a reduced IDCT decodes it at 1/4 of its size: the full image is never made
    codec::image preview = codec::load("photo.jpg", {.max_size = 1000});
    preview.save("preview.webp");
    println("preview {}x{}", preview.width(), preview.height());

    string boarding_pass = "M1DOE/JANE            EABC123 WAWCDGLO 0334 326Y012A0025 100";
    codec::barcode pass = codec::barcode::pdf417(boarding_pass);
    pass.to_image(3).save("boarding-pass.png");
    println("PDF417 of {}x{} modules", pass.width(), pass.height());
}
```

Output:

```text
preview 1000x750
PDF417 of 120x45 modules
```

### A DKIM-signed message, delivered straight to the recipient's mail server

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    encoding::email m({
        .from    = "alice@example.com",
        .to      = {"bob@example.org"},
        .subject = "Hello",
        .text    = "Straight to your server."
    });
    net::dkim::signer dkim({
        .domain   = "example.com",
        .selector = "mail",
        .key_pem  = crypto::secret_text(crypto::read_secret("dkim.pem").value())
    });
    auto sent = net::smtp::deliver(m, {.dkim = dkim});  // to the MX of example.org, port 25
    println(sent ? sent->reply.to_string() : sent.error().message());
}
```

## Modules

- [async](docs/sgcl/async/README.md): tasks, channels, `select`, timers, cancellation, the reactor
- [codec](docs/sgcl/codec/README.md): images both ways (PNG, JPEG, WebP, GIF, TIFF, EXR, HEIF and more), barcodes and QR codes
- [compress](docs/sgcl/compress/README.md): DEFLATE, gzip, zstd, brotli, xz, LZ4, bzip2; zip, tar and 7z archives
- [concurrent](docs/sgcl/concurrent/README.md): lock-free queues, stacks, maps and sets, with no reclamation scheme
- [core](docs/sgcl/core/README.md): the collector and its pointers, `string`, the containers, `expected`, atomics
- [crypto](docs/sgcl/crypto/README.md): digests, AEADs, X25519, Ed25519, ECDSA, RSA, ML-KEM, ML-DSA, X.509
- [encoding](docs/sgcl/encoding/README.md): JSON, YAML, TOML, XML and XML Schema, CSV, CBOR, protobuf, Avro, ASN.1, e-mail and more
- [hash](docs/sgcl/hash/README.md): CRCs, xxHash, FNV, SipHash and the other non-cryptographic hashes
- [immutable](docs/sgcl/immutable/README.md): persistent vectors, lists, maps and sets
- [io](docs/sgcl/io/README.md): streams, files, the file system, child processes
- [math](docs/sgcl/math/README.md): big integers and decimals, rationals, vectors and matrices, Go's random streams,
  dense linear algebra, special functions and distributions, statistical tests, optimization, quadrature and ODEs
- [net](docs/sgcl/net/README.md): TCP, UDP, DNS, TLS 1.3 and 1.2, HTTP/1.1 and HTTP/2, WebSocket, ACME, SSH, SFTP, SMTP, IMAP and more
- [office](docs/sgcl/office/README.md): XLSX and ODS workbooks read and written, with a password too, Avro container files, Apache Arrow IPC
- [sim](docs/sgcl/sim/README.md): a program's async code run in a world of one seed (the order of the tasks, time, network, disk),
  a test build only
- [slog](docs/sgcl/slog/README.md): structured logging as Go's `log/slog`
- [time](docs/sgcl/time/README.md): dates, time zones, instants and their formats
- [txt](docs/sgcl/txt/README.md): Unicode text: graphemes, normalization, case, collation, bidi, `format`

## Documentation

[docs/](docs/README.md) has a README per module, a page per class and per method with a program that compiles,
[the rules](docs/sgcl/core/README.md#the-rules) of managed objects, and [the garbage
collector](docs/garbage_collector/README.md): how it works, its benchmarks and its diagnostics.

## Dependencies and usage

C++20 and nothing else; CMake 3.18 or newer builds it. Put the tree in your project (here as the directory `sgcl`), link
the library `sgcl` and include a module's header (`sgcl/net/http.h`) or `sgcl/sgcl.h`:

```cmake
cmake_minimum_required(VERSION 3.18)
project(app LANGUAGES CXX)
add_subdirectory(sgcl)
add_executable(app main.cpp)
target_link_libraries(app PRIVATE sgcl)
```

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

An installed library (`cmake --install build --prefix <dir>`) is taken with `find_package(SGCL REQUIRED)` and
`target_link_libraries(app PRIVATE SGCL::sgcl)`, `<dir>` in `CMAKE_PREFIX_PATH`.

Without a build type CMake optimizes nothing, neither the library nor the program. The library's tests and benchmarks
are not a part of such a build. `SGCL_BUILD_TESTS` is on by default only where the tree is configured by itself, and the
tests then need googletest in `external/` (`git submodule update --init`). `SGCL_BUILD_BENCHMARKS` is off everywhere; in
the library's own tree this builds them:

```sh
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DSGCL_BUILD_BENCHMARKS=ON
cmake --build build-release --parallel
```

`sgcl` is a static library by default, a shared one with the option `SGCL_SHARED`. Linking it adds the include
path, the library's settings (`SGCL_DEFINITIONS`), the threads library, the archive of the optional headers' units,
`sgcl_tables` (installed beside the library and exported as `SGCL::sgcl_tables`, which `SGCL::sgcl` links), and, on
Apple's systems, the frameworks the library calls (Security, CoreFoundation, ImageIO, CoreGraphics, Accelerate,
CoreServices, Foundation); in a Release build it hides the program's symbols and drops the library's functions the
program never calls ([config](docs/sgcl/core/config.md#building-and-linking)). The settings of the library
(`SGCL_GENERATIONAL`, `SGCL_LOG_PRINT_LEVEL`, …) are given to its build, not to the program alone
([config](docs/sgcl/core/config.md#setting-a-macro)).

## Compilers and platforms

Written for clang, gcc and MSVC on macOS, Linux and Windows; the current version has been built and tested on Apple
Silicon (macOS, Apple clang) only, the other platforms are pending.

## License

Apache License 2.0, see [LICENSE](LICENSE). The third-party data the library is built with keeps its own license:
the Public Suffix List, which the HTTP client's cookie jar is built on, is under the Mozilla Public License 2.0; the
Unicode Character Database, CLDR and ICU's word lists under the Unicode License V3 (and the word lists' own licenses);
the WHATWG indexes under the BSD 3-Clause License; Brotli's dictionary, from RFC 7932, under the IETF Trust's Revised
BSD License; and more, each with its files, in [NOTICE](NOTICE) and [licenses/](licenses).
