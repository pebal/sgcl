//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/detail/files.h>
#include <sgcl/async/blocking.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/io/reader.h>

#include <concepts>
#include <utility>

namespace sgcl::inline v1::encoding::detail {
    // A value of a format read from a stream of its text, and one that
    // writes its text whole: what the load and the save mixin::file_format
    // carries are made of
    template<class D>
    concept ParsesStream = requires(const io::reader& in) {
        { D::parse(in) } -> std::same_as<expected<D, error>>;
    };

    template<class D>
    concept WritesText = requires(const D& d) {
        { d.to_string() } -> std::same_as<string>;
    };

    // A value's save in a task: the value copied into the frame (a handle:
    // one word, the value shared), the file written on the blocking pool
    template<class D>
    async::task<expected<void, error>> save_task(string path, D value) noexcept {
        co_return co_await async::spawn_blocking([path, value] { return value.save(path); });
    }
}

namespace sgcl::inline v1::encoding::mixin {
    // file_format<D>: the provider of encoding::family::file_format
    // (MIXINS.md §6), a value kept in a file of its format (json, toml,
    // yaml, xml, ini, dotenv, icalendar, vcard, email, plist). Every member
    // has the static load(path), the value of the file, and save(path) of
    // the value, the file made or written over, and their forms for a task,
    // async_load(path) and async_save(path), which do the same on the
    // blocking pool. An error of the file rather than of its text (it does
    // not open, read or write) is errc::io without a place.
    //
    // What it carries, over the class's parse(const io::reader&) and
    // to_string():
    //
    //   load(path), the file opened and its text parsed as it is read, the
    //     file closed after it (detail::with_file);
    //   save(path), the text written as it is (YAML's, TOML's, INI's lines
    //     end in a new line already);
    //   async_load(path) and async_save(path), the class's load and save on
    //     the blocking pool, the value copied into the task's frame.
    //
    // A member whose file is read or written otherwise declares its own
    // load or save, which hides the mixin's, and its async forms still are
    // the mixin's over them: json's and xml's save end the text with a new
    // line, an email is read whole under its limits and saved with its
    // write options, a property list is read in either of its forms and
    // written in the one asked. A class that declares a load or an
    // async_save of other parameters too (json's typed forms, an email's
    // limits) names the mixin's with `using file_format::load;`.
    template<class D>
    class file_format {
    public:
        constexpr file_format() noexcept = default;

        // The path is only read (RULES 4 "Text in"); the file's handle
        // keeps it, so a string of it is made beside the open
        static expected<D, error> load(string_view path)
        requires detail::ParsesStream<D> {
            return detail::with_file(string(path), [](const io::reader& in) { return D::parse(in); });
        }

        // `co_await json::async_load("config.json")`
        static async::task<expected<D, error>> async_load(string path) noexcept {
            co_return co_await async::spawn_blocking([path] { return D::load(path); });
        }

        expected<void, error> save(string_view path) const
        requires detail::WritesText<D> {
            return detail::save_document(path, self().to_string());
        }

        async::task<expected<void, error>> async_save(string path) const noexcept {
            return detail::save_task(std::move(path), self());
        }

    protected:
        constexpr file_format(const file_format&) = default;
        constexpr file_format& operator=(const file_format&) = default;

    private:
        SGCL_INLINE_HOT const D& self() const noexcept {
            return static_cast<const D&>(*this);
        }
    };
}
