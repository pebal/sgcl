//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// What a server of net does with a callable of the program that throws
// inside a unit of a peer's work (DESIGN 1244): it catches it, tells
// on_error, ends that unit and goes on; async::on_unhandled hears nothing.
// The parts the tests of each server share: the two kinds of exception a
// hook throws, the log on_error writes into, and on_unhandled counted.

#include <gtest/gtest.h>
#include <sgcl/async.h>
#include <sgcl/core.h>

#include <atomic>
#include <cstddef>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace hook_throw {
    // A std::exception, and a type that is none (what on_error is then
    // told is a constant text: nothing of the object is read)
    enum class kind { standard, other };
    inline constexpr kind kinds[] = {kind::standard, kind::other};
    inline constexpr const char* what_text = "the program's hook threw";

    [[noreturn]] inline void raise(kind k) {
        if (k == kind::standard) {
            throw std::runtime_error(what_text);
        }
        throw 7;
    }

    // Whether `line` is what on_error is told for an exception of kind k:
    // "<who> threw: <what()>", or "<who> threw"
    inline bool told(std::string_view line, kind k) {
        if (k == kind::standard) {
            return line.ends_with(std::string(" threw: ") + what_text);
        }
        return line.ends_with(" threw");
    }

    // The lines on_error was told, in a managed object its closure holds
    struct Log {
        std::mutex m;
        std::vector<std::string> lines;   // plain: text alone, no tracked word

        size_t size() {
            std::lock_guard g(m);
            return lines.size();
        }

        std::string at(size_t i) {
            std::lock_guard g(m);
            return i < lines.size() ? lines[i] : std::string();
        }
    };

    inline sgcl::function<void(const sgcl::string&)> sink(const sgcl::tracked_ptr<Log>& log) {
        return [log](const sgcl::string& s) {
            std::lock_guard g(log->m);
            log->lines.emplace_back(s.as_string_view());
        };
    }

    // An on_error field DESIGN 1244 added (jsonrpc, snmp, ntp, grpc, sftp,
    // tls, s3, http uploads) set to the log's sink, through a requires-
    // expression: the same test then compiles against the code before the
    // field, where the log stays empty and the test fails (the old-code
    // check, RULES pitfall 15)
    template<class T>
    void tell_into(T& options, const sgcl::tracked_ptr<Log>& log) {
        if constexpr (requires { options.on_error = sink(log); }) {
            options.on_error = sink(log);
        }
    }

    // on_unhandled counted while the object lives, the handler before it
    // put back after (the count read by the test; started again at zero)
    inline std::atomic<int> unhandled = {0};

    inline void count_unhandled(std::exception_ptr) noexcept {
        unhandled.fetch_add(1);
    }

    struct CountUnhandled {
        void (*old)(std::exception_ptr);

        CountUnhandled()
        : old(sgcl::async::on_unhandled(&count_unhandled)) {
            unhandled.store(0);
        }

        ~CountUnhandled() {
            sgcl::async::on_unhandled(old);
        }
    };
}
