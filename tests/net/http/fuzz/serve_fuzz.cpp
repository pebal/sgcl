//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::http::serve's path and handler on any bytes: the file server serve()
// makes, over a directory beside a secret file, on a local socket; the
// input is the target of a GET (and, one input in two, sent raw as the
// whole request). What must hold:
//   - an answer and a close within the deadline of send_and_read, never a
//     crash;
//   - the secret's bytes never in an answer, whatever the target
//     ("..%2f", "%2e%2e", backslashes, NULs, overlong segments), unless the
//     request itself held them (a redirect repeats its target);
//   - a 200 carries exactly one file of the directory, and its
//     Content-Type is the one of that file's extension.
// The server listens on a unix-domain socket in the program's own temporary
// directory, not on the loopback: a TCP connection per input, its client
// side closed first, held each client port in TIME_WAIT for 30 s, and at
// ~1.8k inputs a second the harness took all 16 384 ephemeral ports of
// macOS within ~9 s, so every connect() on the machine failed (the test
// programs beside it on 2026-10-15: fix-load-net). The server's handling of
// a real connection is the same: its reads, the half-close, its answers.
// fuzz timeout: 36 (three deadlines of a 1 MiB input, 33 s, and 3 s to spare: send_and_read)
// Built with libFuzzer (tests/fuzz/run.sh tests/net/http/fuzz/serve_fuzz.cpp)
// or replayed by the library's own driver.
#include <sgcl/net/http/http.h>
#include <sgcl/net/net.h>
#include <tests/common/temp_dir.h>

#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <thread>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    constexpr std::string_view Secret = "TOP-SECRET-7f3a91";

    struct Running {
        std::filesystem::path root;
        net::http::server server;
        string path;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        Running() {
            // a directory of its own per process: libFuzzer's -fork workers
            // borrow the parent's temporary directory, and a fixed name
            // there would be listened on twice
            path = string((sgcl_test::scratch_dir("sock") / "serve.sock").string());
            root = sgcl_test::temp_root() / ("sgcl_serve_fuzz_" + std::to_string(::getpid()));
            std::filesystem::remove_all(root);
            std::filesystem::create_directories(root / "public/site");
            std::ofstream(root / "public/a.txt") << "file a\n";
            std::ofstream(root / "public/site/index.html") << "<p>index</p>\n";
            std::ofstream(root / "public/b.json") << "{\"b\":1}\n";
            std::ofstream(root / "secret.txt") << Secret;
            std::ofstream(root / "public/..secret") << "a dot-dot name inside\n";
            server = net::http::detail::file_server(string((root / "public").string()));
            listener = *net::unix_domain::listen(path);
            serving = async::spawn(server.async_serve(listener));
        }
    };

    // The input written by a thread of its own while this one reads the
    // answers, both under one deadline: a client that wrote everything
    // before reading deadlocked with a server that answers pipelined
    // requests as they come (it stops reading while its answers are not
    // read), once the answers filled the socket's buffers, 8 KB each way
    // for a unix stream socket on macOS (740 pipelined GETs hung).
    //
    // The deadline, derived from the cost of 1 MiB inputs (the largest a
    // run makes, SGCL_FUZZ_MAX_LEN), printed by this code with
    // SGCL_FUZZ_EXCHANGE_TIME=1 (2026-10-16, load 10-13). The worst exchange
    // in sequence: raw pipelined GETs of the index 2557 ms, raw GETs of a
    // file 2189, raw HEADs 1557, raw 404s 1038, one 1 MiB target 5. The
    // index GETs with six harness processes replaying 1 MiB at once: 4329 ms
    // at worst. 9000 ms per MiB is 2.1 times that; with the 2000 ms for the
    // connection and the scheduling of a small input, 11000 ms at 1 MiB is
    // 2.5 times. A server that stops answering or reading is reported here,
    // at the deadline, as "never a wait"; libFuzzer's -timeout (the `// fuzz
    // timeout:` line above, 36 s) is only the net behind it, above three
    // deadlines because the memory mode runs an input over its bound again
    // while it stays over, three runs in one call at most
    // (tests/fuzz/memory.cpp)
    constexpr auto DeadlineBase = std::chrono::milliseconds(2000);
    constexpr auto DeadlinePerMiB = std::chrono::milliseconds(9000);

    std::chrono::milliseconds deadline_for(size_t bytes) {
        return DeadlineBase + std::chrono::milliseconds(DeadlinePerMiB.count() * int64_t(bytes) / (int64_t(1) << 20));
    }

    expected<string, io::error> send_and_read(const net::connection& c, const string& request) {
        static const bool report = std::getenv("SGCL_FUZZ_EXCHANGE_TIME") != nullptr;
        const auto limit = deadline_for(request.size());
        const auto started = std::chrono::steady_clock::now();
        const auto deadline = clock::now() + limit;
        c.set_read_deadline(deadline);
        c.set_write_deadline(deadline);
        std::thread writer([&c, &request] {   // the handles stay on the caller's stack
            (void)c.write(request);
            (void)c.close_write();
        });
        auto all = c.read_all_text();
        writer.join();
        (void)c.close();
        if (report) {   // the numbers of the derivation above
            const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
            std::fprintf(stderr, "exchange: %zu bytes in %lld ms, deadline %lld ms (%.1fx)\n", size_t(request.size()), (long long)took.count(),
                         (long long)limit.count(), double(limit.count()) / double(std::max<int64_t>(took.count(), 1)));
        }
        return all;
    }

    // In managed memory, held by a root: its handles live where tracked
    // words may (a static Running would hold them in a global)
    Running& running() {
        static root_ptr<Running> r = make_tracked<Running>();
        return *r;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    Running& r = running();
    std::string_view in(reinterpret_cast<const char*>(data), size);
    std::string request;
    if (size && (data[0] & 1)) {
        request.assign(in.substr(1));   // the whole request, as it comes
    } else {
        request = "GET /" + std::string(in.substr(size ? 1 : 0)) + " HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n";
    }
    auto c = net::unix_domain::connect(r.path);
    if (!c) {
        return 0;
    }
    auto all = send_and_read(*c, string(request));
    check(all.has_value() || !all.error().is_timeout());   // an answer and a close, never a wait
    if (!all) {
        return 0;
    }
    const std::string_view out = all->as_string_view();
    // the secret's bytes only when the request carried them itself (a
    // redirect's Location repeats the target)
    check(out.find(Secret) == std::string_view::npos || in.find(Secret) != std::string_view::npos);
    // the first answer, when a 200 to a GET: its body (its Content-Length's
    // bytes; pipelined requests answered after it) is one of the files,
    // with its type. A HEAD's 200 has the length and no body
    // (the empty lines a server skips before a request line, RFC 9112 §2.2,
    // skipped here too: "\r\nHEAD ..." is a HEAD, its 200 without a body)
    std::string_view line = request;
    while (line.starts_with("\r\n") || line.starts_with("\n")) {
        line.remove_prefix(line[0] == '\r' ? 2 : 1);
    }
    const bool head_request = line.rfind("HEAD", 0) == 0;
    if (out.rfind("HTTP/1.1 200", 0) == 0 && !head_request) {
        const auto end = out.find("\r\n\r\n");
        check(end != std::string_view::npos);
        const std::string_view head = out.substr(0, end);
        const auto at = head.find("Content-Length: ");
        check(at != std::string_view::npos);
        const size_t length = std::strtoul(std::string(head.substr(at + 16, 12)).c_str(), nullptr, 10);
        const std::string_view body = out.substr(end + 4, length);
        const bool a = body == "file a\n" && head.find("text/plain; charset=utf-8") != std::string_view::npos;
        const bool index = body == "<p>index</p>\n" && head.find("text/html; charset=utf-8") != std::string_view::npos;
        const bool b = body == "{\"b\":1}\n" && head.find("application/json") != std::string_view::npos;
        const bool dots = body == "a dot-dot name inside\n";
        check(a || index || b || dots);
    }
    return 0;
}
