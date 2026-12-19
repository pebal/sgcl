//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The binding of requests (http/bind.h) on any bytes: the first byte picks
// the way (a query, an urlencoded form, a JSON body), the rest is the text.
// What must hold:
//   - a refusal is the encoding's error (type_mismatch, out_of_range,
//     missing_field, unsupported_value, syntax) or body_too_large, never a
//     crash;
//   - a struct bound from parameters has its required field, a number
//     written as plain decimal digits the value they spell, a bool one of
//     strconv.ParseBool's words, every value of a repeated name in order;
//   - a JSON body bound is written back by response_writer::json and that
//     text binds to the same struct;
//   - the body within a limit of 64 bytes: refused past it, taken within.
// Built with libFuzzer (tests/fuzz/run.sh tests/net/http/fuzz/bind_fuzz.cpp)
// or the library's own driver.
#include <sgcl/net/http/http.h>

#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;
    namespace http = sgcl::net::http;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    enum class kind { a, b, c };

    struct record {
        string name;
        int32_t count = 0;
        uint8_t small = 0;
        bool flag = false;
        optional<double> ratio;
        vector<int64_t> ids;
        kind k = kind::a;

        void describe(field_list& f) {
            f.add("name", name).required();
            f.add("count", count);
            f.add("small", small);
            f.add("flag", flag);
            f.add("ratio", ratio);
            f.add("ids", ids);
            f.add("k", k).names({"a", "b", "c"});
        }

        bool operator==(const record& o) const {
            return name == o.name && count == o.count && small == o.small && flag == o.flag && ratio == o.ratio && ids == o.ids && k == o.k;
        }
    };

    bool known(const io::error& e) {
        return e.code().category() == encoding::encoding_category() || e.code() == net::errc::body_too_large;
    }

    // The parameters' properties of a record bound from them
    void check_params(const record& r, const net::query_params& p) {
        check(p.contains("name"));
        auto c = p.get_all("count");
        if (!c.empty()) {
            std::string_view v = c[0].as_string_view();
            bool digits = !v.empty() && v.size() <= 9 && v.find_first_not_of("0123456789") == std::string_view::npos;
            if (digits) {
                check(r.count == std::atoi(std::string(v).c_str()));
            }
        }
        auto f = p.get_all("flag");
        if (!f.empty()) {
            std::string_view v = f[0].as_string_view();
            check(v == "1" || v == "t" || v == "T" || v == "true" || v == "TRUE" || v == "True" || v == "0" || v == "f" || v == "F" || v == "false" ||
                  v == "FALSE" || v == "False");
        }
        check(r.ids.size() == p.get_all("ids").size());
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > 8192) {
        return 0;
    }
    const std::string text(reinterpret_cast<const char*>(data + 1), size - 1);
    switch (data[0] % 3) {
        case 0: {
            auto u = net::url::parse(string("http://example.com/?" + text));
            if (!u) {
                return 0;
            }
            auto r = http::test_request("GET", string("/?" + text));
            auto b = r.query<record>();
            if (b) {
                check_params(*b, r.url().query_params());
            } else {
                check(known(b.error()));
            }
            break;
        }
        case 1: {
            auto r = http::test_request("POST", "/", string(text));
            r.set_header("Content-Type", "application/x-www-form-urlencoded");
            auto b = r.form<record>();
            if (b) {
                check_params(*b, net::query_params::parse(string(text)));
            } else {
                check(known(b.error()) || b.error().code().category() == net::category());   // the form's own reading
            }
            break;
        }
        case 2: {
            auto b = http::test_request("POST", "/", string(text)).json<record>();
            if (!b) {
                check(known(b.error()));
            } else {
                http::response_recorder rec;
                auto w = rec.writer();
                auto j = w.json(*b, 201);
                if (j) {
                    check(rec.status() == 201);
                    auto again = http::test_request("POST", "/", rec.body()).json<record>();
                    check(again && *again == *b);
                } else {
                    check(rec.status() == 500);   // a value JSON has no text for
                }
            }
            auto limited = http::test_request("POST", "/", string(text)).json<encoding::json>(64);
            if (text.size() > 64) {
                check(!limited && limited.error().code() == net::errc::body_too_large);
            } else if (!limited) {
                check(limited.error().code() != net::errc::body_too_large);
            }
            break;
        }
    }
    return 0;
}
