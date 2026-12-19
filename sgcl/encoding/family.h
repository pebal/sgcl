//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The families of encoding (DESIGN 734, 784, MIXINS.md §2–§3): a class is a
// member by one line in its body, `using families =
// sgcl::families<encoding::family::binary_text>;`, and its contract met,
// checked where it is passed (req::declares<T, encoding::family::x>).
// Membership is nominal: a type with the methods and no line is refused. The
// families are static — calls per value, token or element; nothing in the
// library keeps a member it does not know — so a function takes the full
// class, `const req::declares<encoding::family::binary_text> auto&` (a token
// reader or a builder by `auto&`: they change as they go; file_format's load
// is a static, so a template parameter where no object exists). Their shared
// code, where there is any, is a provider in encoding/mixin/ (binary_text:
// the radix codecs' body, base64 and base32; file_format: load, save and
// their tasks; document_ops: the conversions of a document). document
// implies sgcl::family::text (a document's as_string() is its text); no
// other family implies another. The streams of encoding are io's
// (io::family::reader, writer).
#pragma once

#include <sgcl/encoding/error.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <type_traits>

// Named by the contracts, complete where a contract is checked (the
// member's header has them)
namespace sgcl::inline v1::io {
    class reader;   // io/reader.h
    class writer;   // io/writer.h
}

namespace sgcl::inline v1::encoding {
    // The kind of a value of any tree format, as a function over the family
    // of documents asks it (each format's own type() keeps its own kinds:
    // toml's dates, cbor's tags). bytes: a byte string (cbor, plist's
    // data); other: what no other kind names (a date, a tag, a simple value,
    // a UID). New kinds are added at the end.
    enum class value_kind : uint8_t {
        null,
        boolean,
        number,
        string,
        bytes,
        array,
        map,
        other,
    };
}

namespace sgcl::inline v1::encoding::detail {
    // The shapes of the results the contracts ask for
    template<class R>
    concept StringResult = std::same_as<std::remove_cvref_t<R>, string>;

    // optional<X> of any X: a token reader's token or record
    template<class R>
    concept OptionalResult = requires {
        typename std::remove_cvref_t<R>::value_type;
        requires std::same_as<std::remove_cvref_t<R>, optional<typename std::remove_cvref_t<R>::value_type>>;
    };

    // The contracts, each a concept (a compound requirement left unsatisfied
    // in a constexpr variable's initializer crashes Apple clang's AST dump,
    // which tools/header_budget.py and tools/inline_audit.py read; DESIGN 763
    // point 1)
    template<class T>
    concept BinaryTextContract = requires(const T& c, span<const byte> data, const string& text,
                                          const io::writer& w, const io::reader& r) {
        { c.encode(data) } -> StringResult;
        { c.encode(text) } -> StringResult;
        { c.decode(text) } -> std::same_as<expected<vector<byte>, encoding::error>>;
        { c.encoder_to(w) } -> sgcl::req::declares<io::family::writer>;
        { c.decoder_from(r) } -> sgcl::req::declares<io::family::reader>;
    };

    // document: a value of a tree format — its kind, its text (DESIGN 720's
    // table: a string's characters, a number's text, "true"/"false", "" for
    // null, a collection's text), the elements or members it holds, a member
    // by key, an element by position, whether a key is there, the elements
    template<class T>
    concept DocumentContract = requires(const T& t, const string& key, size_t i) {
        { t.value_kind() } -> std::same_as<encoding::value_kind>;
        { t.as_string() } -> StringResult;
        { t.size() } -> std::same_as<size_t>;
        { t[key] } -> std::convertible_to<T>;
        { t[i] } -> std::convertible_to<T>;
        { t.contains(key) } -> std::same_as<bool>;
        { t.elements() } -> std::same_as<slice<const T>>;
    };

    template<class T>
    concept FileFormatContract = requires(const T& t, const string& path) {
        { T::load(path) } -> std::same_as<expected<T, encoding::error>>;
        { T::async_load(path) } -> std::same_as<async::task<expected<T, encoding::error>>>;
        { t.save(path) } -> std::same_as<expected<void, encoding::error>>;
        { t.async_save(path) } -> std::same_as<async::task<expected<void, encoding::error>>>;
    };

    template<class T>
    concept TokenReaderContract = requires(T& t, const T& c) {
        { t.next() } -> OptionalResult;
        { t.async_next() } -> std::same_as<async::task<decltype(t.next())>>;
        { c.last_error() } -> std::same_as<const optional<encoding::error>&>;
    };

    template<class T>
    concept TokenWriterContract = requires(T& t) {
        { t.flush() } -> std::same_as<expected<void, io::error>>;
        { t.async_flush() } -> std::same_as<async::task<expected<void, io::error>>>;
    };

    template<class T>
    concept BuilderContract = requires(T& b, const string& name, const string& value) {
        { b.build() };
        { b.push_back(b.build()) } -> std::same_as<T&>;
        { b.set(name, value) } -> std::same_as<T&>;
    };
}

// The tags, each with its contract over the full class: what a function
// over `const req::declares<encoding::family::x> auto&` may call by name
namespace sgcl::inline v1::encoding::family {
    // Bytes as text and back, on an object (a codec of static forms is called
    // through one too): encode(data) of bytes and of a string's bytes, both a
    // string; decode(text), the bytes or the error at the first character
    // that is not of the text; encoder_to(writer) and decoder_from(reader),
    // the same as io streams (base64, base32, hex, ascii85,
    // quoted_printable). mixin::binary_text is the radix codecs' body
    // (base64, base32)
    struct binary_text {
        template<class T>
        static constexpr bool contract = detail::BinaryTextContract<T>;
    };

    // A value of a tree format (json, toml, yaml, cbor, plist):
    // value_kind(), the kind as any format names it; as_string(), its text
    // whatever its kind (DESIGN 720); size(), the elements of an array or
    // the members of a map; operator[] by key and by position; contains(key);
    // elements(). A document is text too (its as_string()), so it implies
    // sgcl::family::text: it passes wherever text is kept. mixin::document_ops
    // gives the conversions of DESIGN 713 and 720 over value_kind() and
    // as_string() (is_bool … is_string, as_bool … as_double and their
    // fallbacks, empty(); DESIGN 857)
    struct document {
        using implies = sgcl::families<sgcl::family::text>;

        template<class T>
        static constexpr bool contract = detail::DocumentContract<T>;
    };

    // A value kept in a file of its format: the static load(path) and
    // async_load(path), the value of the file; save(path) and
    // async_save(path) of the value, the file made or written over; an error
    // of the file rather than of its text is errc::io without a place (json,
    // toml, yaml, xml, ini, dotenv, icalendar, vcard, email, plist).
    // mixin::file_format gives the four over the class's parse(const
    // io::reader&) and to_string()
    struct file_format {
        template<class T>
        static constexpr bool contract = detail::FileFormatContract<T>;
    };

    // A reader of a text a token or a record at a time: next() the next one
    // (an optional of the format's token or row), nullopt at the end or on an
    // error; async_next() the same in a task; last_error() what stopped it
    // (json::reader, xml::reader, csv::reader)
    struct token_reader {
        template<class T>
        static constexpr bool contract = detail::TokenReaderContract<T>;
    };

    // A writer of a text a token or a record at a time over an io::writer:
    // the writes gather the text, flush() and async_flush() hand it to the
    // stream, the first error kept (json::writer, xml::writer, csv::writer)
    struct token_writer {
        template<class T>
        static constexpr bool contract = detail::TokenWriterContract<T>;
    };

    // A node made a part at a time without a copy of the whole per step:
    // push_back(element), set(name, value), build() handing the node out and
    // leaving the builder empty (json::builder, xml::builder)
    struct builder {
        template<class T>
        static constexpr bool contract = detail::BuilderContract<T>;
    };
}
