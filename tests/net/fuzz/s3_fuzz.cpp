//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// S3 (net::s3) on any bytes; the first byte picks what the rest is:
//   0  a listing as a client reads it (ListBucketResult, ListVersionsResult)
//   1  a LifecycleConfiguration: rules that read write themselves back to
//      XML that reads to the same rules
//   2  an <Error> document
//   3  requests to a server over memory, one after another, separated by
//      two NULs: "METHOD target\n", "Name: value" lines, an empty line,
//      the body. Anonymous requests are allowed (a hook saying yes), the
//      objects at most 1 MB, SSE-S3 on (a master key); every answer is a
//      status the API gives, never 500 (an internal error of the server)
//   4  the client's helpers: a key's path, a bucket name and a key checked
// The parsers read a malloc'd block of exactly the input's bytes (the XML
// goes through encoding::xml, whose own harness reads it so). Built with
// libFuzzer (tests/fuzz/run.sh tests/net/fuzz/s3_fuzz.cpp) or replayed by
// the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/net/http.h>
#include <src/net/s3/types_state.h>
#include <sgcl/net/s3.h>
#include <tests/fuzz/input.h>

#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;
    namespace s3 = sgcl::net::s3;
    namespace sd = sgcl::net::s3::detail;
    namespace http = sgcl::net::http;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    void listing(std::string_view text) {
        sgcl_fuzz::exact in(text);
        auto l = sd::listing_of(in.view());
        check(l || l.error().code() == "MalformedXML");
    }

    void lifecycle(std::string_view text) {
        sgcl_fuzz::exact in(text);
        auto rules = sd::lifecycle_of(in.view());
        if (!rules) {
            check(rules.error().code() == "MalformedXML" || rules.error().code() == "NotImplemented" || rules.error().code() == "InvalidArgument");
            return;
        }
        auto again = sd::lifecycle_of(sd::lifecycle_xml(*rules));
        check(again && *again == *rules);
    }

    void error_document(std::string_view text) {
        sgcl_fuzz::exact in(text);
        auto e = sd::error_of(in.view(), 403);
        check(!e || e->status() == 403);
    }

    void requests(std::string_view text) {
        s3::server_options o;
        o.allow_anonymous = true;
        o.authorize = [](const s3::request_info&) { return true; };
        o.max_object = 1 << 20;
        o.max_part = 1 << 20;
        o.master_key = crypto::secret_bytes(32);
        s3::server srv(s3::storage::memory(), o);
        size_t at = 0;
        int count = 0;
        while (at <= text.size() && count++ < 16) {
            size_t end = text.find(std::string_view("\0\0", 2), at);
            std::string_view one = text.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at);
            at = end == std::string_view::npos ? text.size() + 1 : end + 2;
            size_t eol = one.find('\n');
            std::string_view line = one.substr(0, eol);
            size_t sp = line.find(' ');
            if (sp == std::string_view::npos || sp == 0) {
                continue;
            }
            std::string_view rest = eol == std::string_view::npos ? std::string_view() : one.substr(eol + 1);
            size_t blank = rest.find("\n\n");
            std::string_view head = rest.substr(0, blank);
            std::string_view body = blank == std::string_view::npos ? std::string_view() : rest.substr(blank + 2);
            optional<http::request> req;
            try {
                req = http::test_request(string(line.substr(0, sp)), string(line.substr(sp + 1)), string(body));
            } catch (const std::invalid_argument&) {
                continue;
            }
            while (!head.empty()) {
                size_t nl = head.find('\n');
                std::string_view field = head.substr(0, nl);
                head = nl == std::string_view::npos ? std::string_view() : head.substr(nl + 1);
                size_t colon = field.find(':');
                if (colon == std::string_view::npos || colon == 0) {
                    continue;
                }
                std::string_view value = field.substr(colon + 1);
                while (!value.empty() && value.front() == ' ') {
                    value.remove_prefix(1);
                }
                req->set_header(string(field.substr(0, colon)), string(value));
            }
            http::response_recorder rec;
            srv.async_serve(*req, rec.writer()).wait();
            check(rec.status() != 500);
            (void)rec.body();
        }
        srv.close();
    }

    void helpers(std::string_view text) {
        sgcl_fuzz::exact in(text);
        (void)sd::valid_bucket(in.view());
        if (sd::valid_key(in.view())) {
            std::string p = sd::key_path(in.view());
            check(!p.empty());
        }
        (void)sd::unquoted(in.view());
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    std::string_view text(reinterpret_cast<const char*>(data + 1), size - 1);
    switch (data[0] % 5) {
        case 0: listing(text); break;
        case 1: lifecycle(text); break;
        case 2: error_document(text); break;
        case 3: requests(text); break;
        case 4: helpers(text); break;
    }
    return 0;
}
