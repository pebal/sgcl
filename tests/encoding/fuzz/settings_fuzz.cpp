//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// encoding::settings<T>'s command line on any arguments: the input split at
// NULs is the list of arguments of a type of groups, lists, maps, an enum of
// names, an optional and constraints. What must hold: the settings load
// without a fault or are refused with an error of the layers or of the
// check; settings loaded pass validate, and the same arguments load again to
// a deep_equal snapshot.
// Built with libFuzzer (tests/fuzz/run.sh tests/encoding/fuzz/settings_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/encoding/encoding.h>

#include <cstdint>
#include <string_view>

namespace {
    using namespace sgcl;
    using namespace sgcl::encoding;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    struct tls_settings {
        bool enabled = false;
        string cert;

        void describe(field_list& f) {
            f.add("enabled", enabled);
            f.add("cert", cert).length(0, 16);
        }
    };

    struct server_settings {
        string host = "h";
        int32_t port = 8080;
        vector<string> origins;
        tls_settings tls;

        void describe(field_list& f) {
            f.add("host", host);
            f.add("port", port).min(1).max(65535);
            f.add("origins", origins).length(0, 4);
            f.add("tls", tls);
        }
    };

    enum class mode { dev, prod };

    struct app_settings {
        server_settings server;
        bool verbose = false;
        double ratio = 0.5;
        mode run = mode::dev;
        map<string, int32_t> limits;
        optional<uint16_t> workers;
        vector<int64_t> ports;
        set<string> tags;

        void describe(field_list& f) {
            f.add("server", server);
            f.add("verbose", verbose);
            f.add("ratio", ratio).min(0).max(1);
            f.add("run", run).names({"dev", "prod"});
            f.add("limits", limits);
            f.add("workers", workers);
            f.add("ports", ports);
            f.add("tags", tags).one_of({"a", "b"});
        }
    };
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    const std::string_view in(reinterpret_cast<const char*>(data), size);
    settings<app_settings>::options o;
    o.watch = false;
    size_t at = 0;
    while (at <= in.size() && o.arguments.size() < 64) {
        const size_t nul = in.find('\0', at);
        o.arguments.push_back(string(in.substr(at, nul == std::string_view::npos ? std::string_view::npos : nul - at)));
        if (nul == std::string_view::npos) {
            break;
        }
        at = nul + 1;
    }
    auto s = settings<app_settings>::load(o);
    if (!s) {
        check(!s.error().message().empty());
        return 0;
    }
    auto now = s->get();
    check(bool(now));
    check(validate(*now).empty());
    auto again = settings<app_settings>::load(o);
    check(bool(again));
    check(deep_equal(*again->get(), *now));
    return 0;
}
