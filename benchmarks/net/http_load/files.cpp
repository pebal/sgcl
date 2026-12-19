//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A file server for the HTTP load test (run.sh's load/main.go): the files
// of a directory by http::file_server, GET /<name>. gofiles/main.go is Go's
// http.FileServer over the same directory.
//
//   SGCL_WORKERS=N bench_http_files <directory> [address=:18080] [mode=dir]
//
// mode: dir (the directory by its path, as before io::fs trees), dir_fs (an
// io::dir_fs tree: sendfile by its descriptor), memory (the directory's
// files read into an io::memory_fs: read_at into the body); plain (dir with
// precompressed off: the file server before g4a's variants)
#include <sgcl/net/http/http.h>
#include <sgcl/io/print.h>
#if !defined(SGCL_BENCH_FILES_BASE)
#include <sgcl/io/virtual_fs.h>
#endif

#include <cstdlib>
#include <string>

using namespace sgcl;

int main(int argc, char** argv) {
    if (argc < 2) {
        io::println("usage: bench_http_files <directory> [address] [mode]");
        return 2;
    }
    const string dir(argv[1]);
    const string address(argc > 2 ? argv[2] : ":18080");
    const std::string mode = argc > 3 ? argv[3] : "dir";
    net::http::server srv;
#if defined(SGCL_BENCH_FILES_BASE)
    srv.route("GET /{path...}", net::http::file_server(dir));
#else
    if (mode == "dir_fs") {
        srv.route("GET /{path...}", net::http::file_server(io::dir_fs(dir).value()));
    } else if (mode == "memory") {
        auto mem = io::memory_fs();
        auto disk = io::dir_fs(dir).value();
        const auto listing = disk.read_dir(".").value();   // named: a range over a temporary's value() dangles
        for (auto& e : listing) {
            if (!e.is_directory()) {
                (void)mem.write_file(e.name, disk.read_file(e.name).value().as_slice());
            }
        }
        srv.route("GET /{path...}", net::http::file_server(mem));
    } else if (mode == "plain") {
        srv.route("GET /{path...}", net::http::file_server(dir, {.precompressed = false}));
    } else {
        srv.route("GET /{path...}", net::http::file_server(dir));
    }
#endif
    auto r = srv.serve(address);
    if (!r) {
        io::println("serve: {}", r.error().message());
        return 1;
    }
}
