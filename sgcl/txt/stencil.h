//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE
#include <sgcl/core/detail/handle_word.h>   // the atomic protocol

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/variant.h>
#include <sgcl/core/ordered_map.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/format.h>
#include <sgcl/txt/family.h>
#include <sgcl/txt/mixin/renderer.h>
#include <sgcl/core/family.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <string_view>
#include <type_traits>
#include <utility>

// A text written from a pattern that the program did not write: a page, a
// letter, a report, whose shape lives in a file and is changed by whoever
// owns the words rather than by whoever owns the program. The shape is
// text with actions in it — {{ name }}, {{ if }}, {{ range }} — and the
// values that go in are handed over by the caller.
//
// Why this is here and not somewhere of its own. A template writes
// values, and writing a value is what format.h does: the field after the
// colon is the format_spec of that header, read by its read_spec and
// written by its writers, so {{ total:>8.2f }} pads and rounds exactly as
// format("{:>8.2f}", total) does, and the field is measured in the
// columns the text takes rather than in its bytes. Nothing about writing
// a number or padding a field is written a second time here; this header
// adds the walking of a shape, and nothing else.
//
// The one place that is not true, and it is a colon. A pattern knows the
// type of every value where it is read, so it knows whether a second
// colon opens a specification for what the value holds or is merely a
// character to pad with: format("{::>4}", 7) is a seven padded to four
// with colons, because a number holds nothing. A template knows no types
// at all — the values arrive long after the source is read — so the
// second colon is always read as opening one, a value being able to hold
// other values, and where it turns out not to the nested part is dropped
// and the rest of the field kept. So {{ n::>4 }} over 7 writes 7 and not
// :::7. A fill of colons is the whole of what is lost, and writing it
// another way costs nothing: {{ n:c>4 }}, or any other character.
//
// The two halves and why they are two. A template is read once and
// written many times — that is the whole of what it is for — so parsing
// and rendering are separate calls with the compiled form in between:
//
//     auto t = txt::stencil::parse(source);
//     if (!t) { /* the source is not a template */ }
//     string page = t->render(data);
//
// Nothing throws. A source that does not parse is a thing that really
// happens — a file somebody edited — so it is an answer and not an
// exception, as a pattern read where the program runs is in format.h:
// parse gives back an expected, whose stencil_error says where and why
// it stopped. The one exception is the program's own mistake: a value of
// the program rendered through a view whose code (a getter, a text form,
// a describe) changes what holds the element being read throws
// logic_error (render, DESIGN 1514, 1522).
//
// Where the values come from. C++20 has no reflection, so this cannot
// walk the fields of a struct of the caller's and does not pretend to:
// the caller builds a value, which is text, a number, a truth, nothing,
// a list, or a mapping of names to more of the same, and writes it with
// braces so that the call reads as data:
//
//     txt::value data = txt::object{
//         {"user", txt::object{{"name", "Ada"}, {"admin", true}}},
//         {"scores", txt::list{91.5, 88.0}},
//     };
//
// What this deliberately does not do, and it is a boundary and not a gap.
// There is no escaping that knows where a value lands. Go has that in
// html/template — it reads the HTML around a field and escapes for an
// attribute, a URL or a script accordingly — and so does html_stencil
// (html_stencil.h), this syntax with a page of HTML, which rewrites the
// steps read here. A stencil writes what its values hold: escape_html is a
// function of the pipeline, asked for by name, and the safety of the HTML
// is the caller's.
namespace sgcl::inline v1::txt {
    namespace detail {
        struct ValueList;
        struct ValueObject;

        // How the renderer walks what a value holds without any of it
        // becoming part of what a caller may reach for. A template needs
        // the elements of a list and the names of a mapping in order;
        // nobody else does, and a public way of asking would be a
        // promise about the shape of the thing rather than about what it
        // holds.
        struct ValueReach;

        // Reads a source into the steps of a stencil (below the class)
        struct StencilParser;
        struct StencilReader;
        // What stencil_set and html_stencil reach of a stencil (src/txt/stencil_set.cpp)
        struct StencilSetAccess;

        // A text a value is made of other than a string: a text slice, or
        // what a view of text is made of (a literal or another array of
        // char, a pointer, a std::string, a std::string_view)
        template<class T>
        concept OtherText = !std::same_as<std::remove_cvref_t<T>, string>
                         && (std::is_convertible_v<const T&, string_slice> || std::is_convertible_v<const T&, std::string_view>);
    }

    // What a value is. Scoped, so that `list` and `object` here and the
    // two classes of those names below do not have to fight over the
    // words: a value_kind::list is what a txt::list makes.
    enum class value_kind : uint8_t {
        none,
        boolean,
        integer,
        real,
        text,
        list,
        object,
    };

    // One value handed to a template. Seven shapes, held in a variant of
    // the library — which is what keeps the two pointers of the compound
    // shapes at a fixed word of their own, where the collector looks —
    // and the two that hold other values reach them through a
    // tracked_ptr, since a value that held a vector of values by
    // membership would be a type of infinite size.
    //
    // Thirty-two bytes, the same as a string and a tag: nothing here is
    // allocated for a number or a truth, and text costs what a string of
    // this library costs, which is a pointer to characters that are
    // shared and never copied.
    class value {
    public:
        // Nothing at all, which is also what a name nobody gave answers
        // to: {{ missing }} writes nothing rather than stopping
        value() noexcept = default;

        SGCL_INLINE_HOT value(std::nullptr_t) noexcept {
        }

        // A truth, and only a bool: a template, so that no pointer and no
        // array (a literal) reaches it by a conversion to bool ahead of
        // the text (a plain value(bool) took "abc" for true)
        template<std::same_as<bool> B>
        SGCL_INLINE_HOT value(B v) noexcept
        : _held(bool(v)) {
        }

        // Every whole number arrives as the widest one; a char and a
        // char32_t are refused below. An unsigned one past the widest
        // signed one is held as the real number nearest it rather than
        // wrapped round into a negative one
        template<class T>
        requires std::integral<T> && (!std::same_as<std::remove_cv_t<T>, bool>)
                 && (!std::same_as<std::remove_cv_t<T>, char>)
                 && (!std::same_as<std::remove_cv_t<T>, char32_t>)
        SGCL_INLINE_HOT value(T v) noexcept
        : _held(static_cast<long long>(v)) {
            if constexpr (std::is_unsigned_v<T> && sizeof(T) >= sizeof(long long)) {
                if (v > T(std::numeric_limits<long long>::max())) {
                    _held = static_cast<double>(v);
                }
            }
        }

        template<class T>
        requires std::floating_point<T>
        SGCL_INLINE_HOT value(T v) noexcept
        : _held(static_cast<double>(v)) {
        }

        // A text, kept as the string it is
        SGCL_INLINE_HOT value(const string& v) noexcept
        : _held(v) {
        }

        SGCL_INLINE_HOT value(string&& v) noexcept
        : _held(std::move(v)) {
        }

        // Any other text, made a string: a piece of a string or another
        // slice (copied, the whole of a string its own object), a literal
        // or another array of char (up to its first NUL or its end), a
        // pointer (up to its NUL, a null one the empty text), a
        // std::string. One template for them, an exact match for each, so
        // that a text converts to a value in one step where a value is
        // copy-initialized ({"title", "Sets"} in an object) and none of
        // them is ambiguous between the string and the slice it could
        // also become
        template<class T>
        requires detail::OtherText<T>
        SGCL_INLINE_HOT value(const T& v)
        : _held(_other_text(v)) {
        }

        // A list written as braces holding values, so that one nested
        // inside a mapping needs no type named at all:
        // {"tags", {"one", "two"}}. The trap of the language comes with
        // it and is worth saying out loud: value v{"one"} is a list of
        // one piece of text, where value v("one") is the text — the
        // initializer list wins in copy-list-initialization, as it does
        // everywhere else in C++.
        value(std::initializer_list<value> items) noexcept;

        // A list of the values of a container: a vector, a dynamic_array,
        // a slice or a class of the program's that declares
        // family::elements<value> (DESIGN 887, 1028), and beside it any
        // other contiguous values (an array on the stack) as a span. Every
        // form copies the values into the list, so the container may change
        // afterwards
        value(const req::declares<sgcl::family::elements<value>> auto& items) noexcept
        : value(_values_of(items.as_slice())) {
        }

        // An expected of such an object, passed whole (value(read_items())),
        // is taken as its value: copied as the container is; without a value,
        // bad_expected_access<E> with the error's message, as value(*e) throws
        // (DESIGN 1079)
        // (Explicit, unlike the member form: an expected converts to a
        // value through its own conversion of the value (DESIGN 220), and an
        // implicit form beside it made `value v = e` ambiguous; DESIGN 1079)
        template<class B, class E>
        requires req::declares<B, sgcl::family::elements<value>>
        explicit value(const expected<B, E>& items)
        : value(items.value()) {
        }

        value(span<const value> items) noexcept;

        // A char is a byte of UTF-8 and not a small number here, so it is
        // refused rather than quietly written as 65: text is what a piece
        // of text is. No constructor above takes one (the numbers leave it
        // out, the truth is a bool and nothing else); it is refused by name
        // so that the refusal says a character is neither a number nor a
        // truth. A char32_t the same. "A" is the text, int('A') the number.
        value(char) = delete;
        value(char32_t) = delete;

        SGCL_INLINE_HOT value_kind kind() const noexcept {
            return value_kind(_held.index());
        }

        SGCL_INLINE_HOT bool is_none() const noexcept {
            return kind() == value_kind::none;
        }

        // What an `if` and a `with` ask, and what `default` calls empty.
        // The rule is the one a reader of Go or of Python expects:
        // nothing, false, a number that is nought, text with no
        // characters and a list or a mapping with no elements are all
        // false, and everything else is true.
        SGCL_API bool truthy() const noexcept;

        // The value a name stands for inside this one, or null where
        // this is not a mapping or holds no such name. A pointer and not
        // an optional: what comes back lives in the mapping and is not
        // copied, and a template asks this once per field of every row.
        const value* find(string_view name) const noexcept;

        // The n-th element of a list, or null
        const value* at(size_t index) const noexcept;

        // How many elements a list or a mapping holds; nought for
        // everything else, which is what makes `range` over a number
        // take the empty road rather than a wrong one
        size_t size() const noexcept;

        SGCL_INLINE_HOT const string* text() const noexcept {
            return get_if<string>(&_held);
        }

        // What this holds, written the way format.h would write it. The
        // specification is the one the template gave, and a value that
        // refuses it — {:d} over a name — is written with the type
        // letter dropped and the field kept, which is the one answer
        // that is total and still honours the column the template asked
        // for. Nothing here is a second implementation of anything:
        // every alternative goes to detail::write_one.
        SGCL_API void write(format_sink& out, const format_spec& spec,
                   std::string_view nested = {}) const noexcept;

        // The same as a string, with no specification: what a pipeline
        // function is given when it wants characters (a conversion of
        // any value, hence to_string: json's as_string() is the string a
        // string node holds, and nothing for any other)
        SGCL_API string to_string() const;

        friend struct detail::ValueReach;

    protected:
        // What the two classes below reach for. A mapping is built by
        // its own type and nowhere else, so this is theirs and not the
        // world's.
        void _become_object() noexcept;

        detail::ValueObject* _as_object() noexcept;

    private:
        // The span over a container's slice, which lives to the end of the
        // delegating constructor's call that reads it
        SGCL_INLINE_HOT static span<const value> _values_of(const slice<const value>& all) noexcept {
            return span<const value>(all.data(), all.size());
        }

        // A text slice by string's constructor from it (the whole of a
        // string the same object, a piece copied); any other text by the
        // string constructor of its kind (an array up to its first NUL or
        // its end, a pointer up to its NUL, a null one the empty text)
        template<class T>
        SGCL_INLINE_HOT static string _other_text(const T& v) {
            if constexpr (std::is_convertible_v<const T&, string_slice>) {
                return string(string_slice(v));
            } else {
                return string(v);
            }
        }

        variant<monostate, bool, long long, double, string,
                tracked_ptr<detail::ValueList>, tracked_ptr<detail::ValueObject>> _held;
    };

    namespace detail {
        // The two shapes that hold other values. Each is a struct of its
        // own rather than an alias of the container it wraps, so that
        // the pages these are allocated from hold nothing else: a
        // template walking a list of rows touches them one after another
        // and they lie together.
        struct ValueList {
            vector<value> items;

            ValueList() = default;

            SGCL_INLINE_HOT explicit ValueList(std::initializer_list<value> il) noexcept
            : items(il) {
            }

            SGCL_INLINE_HOT explicit ValueList(span<const value> v) noexcept
            : items(v.begin(), v.end()) {
            }
        };

        // Insertion order and not the order of a hash: a template that
        // walks a mapping must write the same page twice running, and
        // the order the caller wrote is the only one anybody can
        // predict.
        struct ValueObject {
            ordered_map<string, value> fields;

            ValueObject() = default;

            SGCL_API explicit ValueObject(std::initializer_list<pair<string, value>> il) noexcept;
        };
    }

    // The two shapes written as data. Each is a value and adds nothing
    // to it — no member, nothing virtual — so it is a value wherever one
    // is wanted and the slicing that gives is the point rather than a
    // hazard. They exist because a brace on its own cannot say which of
    // the two was meant.
    class list : public value {
    public:
        // An empty list, not nothing: a list made with no elements is
        // still a list, which a template walks as one
        SGCL_INLINE_HOT list() noexcept
        : value(std::initializer_list<value>{}) {
        }

        SGCL_INLINE_HOT list(std::initializer_list<value> items) noexcept
        : value(items) {
        }

        // The values of a container, copied (value's constructor of a
        // container: the family form and the span)
        explicit list(const req::declares<sgcl::family::elements<value>> auto& items) noexcept
        : value(items) {
        }

        // An expected of such an object, passed whole (list(read_items())), is
        // taken as its value: copied as the container is; without a value,
        // bad_expected_access<E> with the error's message, as list(*e) throws
        // (DESIGN 1079)
        template<class B, class E>
        requires req::declares<B, sgcl::family::elements<value>>
        explicit list(const expected<B, E>& items)
        : list(items.value()) {
        }

        SGCL_INLINE_HOT explicit list(span<const value> items) noexcept
        : value(items) {
        }
    };

    class object : public value {
    public:
        SGCL_API object() noexcept;

        SGCL_API object(std::initializer_list<pair<string, value>> fields) noexcept;

        // Built a field at a time, for a mapping whose names are not
        // known where the program is written
        void set(const string& name, const value& v) noexcept;
    };

    //--------------------------------------------------------------------
    // Where a source stopped being a template, for whoever has to fix it.
    // A byte offset alone is no use to a person looking at a file, so the
    // line and the column come with it, both counted from one.
    //--------------------------------------------------------------------
    class SGCL_TYPE_VISIBLE stencil_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        SGCL_INLINE_HOT stencil_error(size_t offset, size_t line, size_t column, const char* reason) noexcept
        : _offset(offset)
        , _line(line)
        , _column(column)
        , _reason(reason) {
        }

        // The same in a file of a set (stencil_set): its name
        SGCL_INLINE_HOT stencil_error(size_t offset, size_t line, size_t column, const char* reason,
                                      const string& file) noexcept
        : _offset(offset)
        , _line(line)
        , _column(column)
        , _reason(reason)
        , _file(file) {
        }

        // The byte the reading stopped on
        SGCL_INLINE_HOT size_t offset() const noexcept {
            return _offset;
        }

        SGCL_INLINE_HOT size_t line() const noexcept {
            return _line;
        }

        SGCL_INLINE_HOT size_t column() const noexcept {
            return _column;
        }

        // Why, in a few words
        SGCL_INLINE_HOT string message() const noexcept {
            return string(_reason);
        }

        // The name of the file of a set the place is in; empty for a
        // template of its own and for a limit of a render
        SGCL_INLINE_HOT const string& file() const noexcept {
            return _file;
        }

    private:
        friend struct detail::StencilSetAccess;

        size_t _offset;
        size_t _line;
        size_t _column;
        const char* _reason;
        string _file;
    };

    //--------------------------------------------------------------------
    // A function of the pipeline: {{ name | upper }}, {{ n | default 0 }}.
    // What comes down the pipe is the first argument and whatever was
    // written after the name is the second — literals and paths both,
    // already worked out. A function answers a value, so functions
    // compose and one may hand a list to the next.
    //
    // It must be pure of side effects. A render that does not fit the
    // room it was given writes one step again, so a function may be
    // called twice for the same field; nothing else depends on it.
    //--------------------------------------------------------------------
    using stencil_function = function<value(const value&, span<const value>)>;

    namespace detail {
        SGCL_API string escape_html_text(const string& text);
    }

    // The names a template may call. Built with the six that are always
    // there and added to by the caller; handed to parse, which resolves
    // every name written in the source against it, so a template calling
    // a function nobody wrote fails to parse rather than writing nothing
    // where a word was wanted.
    class stencil_functions {
    public:
        SGCL_API stencil_functions() noexcept;

        // Replaces a name already there, which is how a caller overrides
        // one of the six.
        //
        // The function must be pure of side effects, and this is the
        // place to say so rather than only up beside the type: whoever
        // writes one is looking here. A render that does not fit the
        // room it was given writes one step again — one field, into room
        // twice the size, rather than the page — so the pipeline of that
        // field runs a second time, path and all. Which field it is
        // depends on where the page happens to cross a kilobyte and each
        // doubling after it, so a function that counts, logs or reads a
        // clock will be right on most pages and wrong on some, and the
        // some are not the ones anybody tests. Nothing else in a render
        // depends on it.
        SGCL_INLINE_HOT void add(const string& name, stencil_function fn) noexcept {
            _named.insert_or_assign(name, std::move(fn));
        }

        SGCL_INLINE_HOT const stencil_function* find(string_view name) const noexcept {
            auto i = _named.find(name);
            return i == _named.end() ? nullptr : &i->second;
        }

        // The six that are always there, shared by every template that
        // does not ask for a table of its own
        SGCL_API static const stencil_functions& builtin() noexcept;

    private:
        ordered_map<string, stencil_function> _named;
    };

    namespace detail {
        //----------------------------------------------------------------
        // The compiled form. A template is read once and walked many
        // times, so the reading writes down steps and the walking never
        // looks at a character of the source except to copy a run of it
        // out — the same division format.h makes between the pattern the
        // compiler read and the parts it left behind.
        //
        // Where the two differ is what the steps can do. A format
        // pattern is a straight line; a template branches and loops, so
        // a step carries a target and the walk is a program counter
        // rather than a loop over parts.
        //----------------------------------------------------------------
        enum class StencilOp : uint8_t {
            text,       // write the run of source at [a, a + b)
            write,      // work out expression a, write it
            branch,     // work out expression a; if it is false, go to b
            jump,       // go to b
            enter,      // `with`: if expression a is true, make it the dot; else go to b
            leave,      // give the dot back
            loop,       // `range`: open expression a; if it is empty, go to b
            repeat,     // one element on; if there is one, go back to b
            escaped,    // work out expression a, write it through the escaper, b its context (html_stencil)
            extra,      // write the run of the stencil's own text at [a, a + b) (html_stencil's rewritten text)
            call,       // run the template of call b with expression a as its dot (NoExpr: nothing)
            ret,        // the end of a template: back to the step after its call
            nonce,      // html_stencil: ` nonce="…"` where a render was given a nonce, nothing otherwise
        };

        // The expression of a call that was written none ({{ template "x" }})
        inline constexpr uint32_t NoExpr = UINT32_MAX;

        struct StencilStep {
            StencilOp op = StencilOp::text;
            uint32_t a = 0;
            uint32_t b = 0;
        };

        // One thing a field asks for: a path, possibly from the root,
        // possibly a literal, then the functions it is piped through,
        // then how it is to be written.
        struct StencilExpr {
            enum class origin : uint8_t { dot, root, literal };

            origin from = origin::dot;
            uint32_t lit = 0;           // the literal, when from == literal
            uint32_t path_at = 0;       // the first of its names
            uint32_t path_size = 0;
            uint32_t pipe_at = 0;       // the first of its stages
            uint32_t pipe_size = 0;
            format_spec spec;
            // What a second colon handed on to the elements, kept as
            // offsets into the source rather than as a view, so that a
            // compiled template points at nothing that can move. The
            // flag keeps the difference format.h rests on: a nested
            // specification that is there and empty, {::}, is not the
            // same as one that was never written.
            uint32_t nested_at = 0;
            uint32_t nested_size = 0;
            bool has_nested = false;
        };

        // What one field may hand to one function. Past this the
        // template is refused, which keeps the working room of a render
        // on the stack and out of the allocator.
        inline constexpr size_t MaxArgs = 8;

        struct StencilStage {
            uint32_t fn = 0;            // which of the resolved functions
            uint32_t args_at = 0;       // the first of its arguments
            uint32_t args_size = 0;
            uint32_t name_at = 0;       // its name in the source, for html_stencil's trusted values
            uint32_t name_size = 0;
        };

        struct HtmlStencilBuilder;

        // How an html_stencil writes a value where the HTML around it says:
        // the value, the field's specification and the context of the step
        using StencilEscaper = void (*)(format_sink& out, const value& v, const format_spec& spec,
                                         std::string_view nested, uint32_t context);

        // One open loop: what it walks, where it has got to, and what
        // `owned` held before it opened. Out here rather than inside the
        // walk because the walk is now handed its room instead of
        // standing on it, and the two callers that hand it over have to
        // be able to name the type.
        struct StencilFrame {
            const ValueList* items = nullptr;
            const ValueObject* fields = nullptr;
            decltype(std::declval<const ValueObject&>().fields.begin()) it {};
            size_t index = 0;
            size_t mark = 0;
        };
    }

    //--------------------------------------------------------------------
    // How much one render may make and do. A template the program wrote
    // is code and is rendered with render(data), unbounded; one read from
    // outside the program is rendered with these, because its words can
    // ask for far more than its size: a range inside a range over the same
    // list writes the list's size to the power of the nesting, and a field
    // of width 65535 in a loop writes that much every turn. A render past
    // either limit stops and answers a stencil_error, without making the
    // rest of the page.
    //--------------------------------------------------------------------
    struct stencil_options {
        size_t max_output = size_t(16) << 20;      // the bytes of the page: 16 MiB
        uint64_t max_steps = uint64_t(1) << 24;    // the steps walked (a text, a field, a test, a turn of a loop, a call)
        size_t max_depth = 256;                    // the templates called inside one another ({{ template }})
    };

    namespace detail {
        // What a bounded render has left, and why it stopped
        struct StencilBudget {
            size_t max_output;
            uint64_t max_steps;
            const char* why = nullptr;
            size_t max_depth = 256;
            std::string_view nonce;   // html_stencil: written into its own <script> and <style> tags
        };

        // The bytes an escaper (html_stencil's) may still write in a
        // bounded render, set by the walk around each escaped step: past
        // them it stops making the value's text, which escaping makes
        // longer still, and counts one byte more than it may, so the walk
        // reports max_output. Unbounded (-1) everywhere else
        SGCL_API extern thread_local constinit size_t stencil_escape_room;

        struct StencilEscapeRoom {
            explicit StencilEscapeRoom(size_t room) noexcept {
                stencil_escape_room = room;
            }
            ~StencilEscapeRoom() {
                stencil_escape_room = size_t(-1);
            }
            StencilEscapeRoom(const StencilEscapeRoom&) = delete;
            StencilEscapeRoom& operator=(const StencilEscapeRoom&) = delete;
        };
    }

    namespace detail {
        // A stencil's program (stencil::_s)
        struct StencilState;   // src/txt/stencil_state.h (the library's alone)
    }

    //--------------------------------------------------------------------
    // The template itself: a source read into steps, and a render that
    // walks them.
    //
    // The source is kept rather than copied out of. A string of this
    // library is shared and immutable, so holding it costs a pointer and
    // no characters, and every run of literal text in the page is then a
    // pair of offsets into it and is written out whole.
    //--------------------------------------------------------------------
    class stencil
    : public mixin::renderer<stencil> {
    public:
        using families = sgcl::families<family::renderer>;

        SGCL_API stencil() noexcept;

        // A copy shares the program, which never changes once read; a move
        // is a copy, so a stencil moved from renders as it did (DESIGN 408:
        // still one to render), never a missing state
        stencil(const stencil&) noexcept = default;
        stencil& operator=(const stencil&) noexcept = default;

        // The common call, with the six built-in functions and nothing
        // else. What comes back where the source is not a template is the
        // error: where and why the reading stopped. (The built-in
        // functions are copied without a throw, so nothing here throws;
        // a table of the program's is copied with its callables'.)
        SGCL_API static expected<stencil, stencil_error> parse(const string& source) noexcept;

        // The whole of it. The template copies the functions of the
        // table it calls into a table of its own, so `functions` need
        // not outlive it: one built on the stack of the caller will do.
        static expected<stencil, stencil_error> parse(const string& source,
                                                      const stencil_functions& functions);

        // The template a literal in the program spells, with either of
        // parse's tables: parse's value, or bad_expected_access<stencil_error>
        // with parse's message. A source read from outside (a file, a
        // setting) is parsed; one the program itself wrote is constructed
        // (DESIGN 234). The functions it calls are copied, as by parse
        SGCL_INLINE_HOT explicit stencil(const string& source)
        : stencil(parse(source).value()) {
        }

        SGCL_INLINE_HOT explicit stencil(const string& source, const stencil_functions& functions)
        : stencil(parse(source, functions).value()) {
        }

        // parses(source), whether a source is a template at all: from
        // mixin::renderer

        SGCL_API string render(const value& data) const;

        // A value of the program through a view of its type
        // (mapper_view<T>() for its default view): a record a mapping of
        // the view's readable entries, every value under it data of the
        // template; made into a value, then rendered. logic_error when the
        // program's code the walk runs changes what holds the element being
        // read (a vector or a deque grown or shifted, an optional emptied, a
        // variant's alternative, a hashed container's count). A getter's
        // value that is not plain is walked where it lies when the getter
        // made it, else from a copy the walk holds (the getter called once
        // more), the place it gave looked at first; a record reached again
        // on the way down (a pointer, a getter's reference) is the mapping
        // made for it, the value put inside itself ("..."). What it does not
        // catch: an entry erased by its own code, an erase and an
        // insert that leave a vector's count and first element as they were,
        // the program's own sequence type whose begin(), size() or iterator
        // changes what holds it, and a getter returning a reference to an
        // object that cannot be copied, below a holder the walk does not
        // note (read across the program's code; core's mark lifts it)
        template<class T>
        string render(const T& data, const mapper_view<T>& view) const;

        // The same into room the caller lends: what fits is written and
        // the whole size comes back, whether or not it fitted, so a
        // caller may ask with an empty buffer and then size one. The
        // same contract format_to has.
        SGCL_API size_t render_to(span<char> buffer, const value& data) const;

        // The same within the options' limits: the page (or its size), or
        // a stencil_error saying which limit the render reached. Its
        // offset is 0 and its line and column 1: the limit is the whole
        // render's and not a place in the source. Of render_to's buffer,
        // the page up to and including the step that passed a limit has
        // been written as far as the buffer holds, which may be more than
        // max_output bytes
        SGCL_API expected<string, stencil_error> render(const value& data, const stencil_options& options) const;

        SGCL_API expected<size_t, stencil_error> render_to(span<char> buffer, const value& data,
                                                  const stencil_options& options) const;

        // How many steps the source came to — nothing a program needs,
        // and what a test asks to know that a page of text is one step
        // and not four hundred
        SGCL_API size_t steps() const noexcept;

        SGCL_API const string& source() const noexcept;

    private:
        friend struct detail::StencilReader;
        friend struct detail::HtmlStencilBuilder;
        friend struct detail::StencilSetAccess;

        SGCL_API const value* _resolve(const detail::StencilExpr& e, const value* dot,
                              const value* root) const noexcept;

        SGCL_API value _eval(const detail::StencilExpr& e, const value* dot, const value* root) const;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT stencil(sgcl::detail::FromWord, const tracked_ptr<detail::StencilState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::StencilState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::StencilState>& _handle_word() const noexcept {
            return _s;
        }

        // The program read from the source, in the library (DESIGN 571:
        // detail::StencilState, src/txt/stencil_state.h): one word, shared
        // by the copies, as the template never changes once read
        tracked_ptr<detail::StencilState> _s;
    };
}

//------------------------------------------------------------------------------
// The value, whose compound halves could not be defined until the two
// structs they point at were
//------------------------------------------------------------------------------
namespace sgcl::inline v1::txt {
    namespace detail {
        // A value of the program as a value of a template: numbers, texts
        // and truths as they are, an enum by its entry's names, an optional
        // or a pointer its value or nothing, a container a list, a map and
        // a record a mapping (a record through the views in force, a record
        // of one value its value form), a variant its alternative; json and
        // what has no text nothing. Bounded by the depth, past which (a
        // cycle) nothing
        SGCL_API value viewed_value(const void* p, const sgcl::detail::ValueOps* ops, sgcl::detail::CallView call);
    }

    template<class T>
    string stencil::render(const T& data, const mapper_view<T>& view) const {
        return render(detail::viewed_value(std::addressof(data), sgcl::detail::value_ops<T>(), sgcl::detail::MapperAccess::call(view)));
    }

    SGCL_INLINE_HOT value::value(std::initializer_list<value> items) noexcept
    : _held(make_tracked<detail::ValueList>(items)) {
    }

    SGCL_INLINE_HOT value::value(span<const value> items) noexcept
    : _held(make_tracked<detail::ValueList>(items)) {
    }

    SGCL_INLINE_HOT void value::_become_object() noexcept {
        _held = make_tracked<detail::ValueObject>();
    }

    SGCL_INLINE_HOT detail::ValueObject* value::_as_object() noexcept {
        auto o = get_if<tracked_ptr<detail::ValueObject>>(&_held);
        return o ? o->get() : nullptr;
    }

    SGCL_INLINE_HOT object::object() noexcept {
        _become_object();
    }

    SGCL_INLINE_HOT void object::set(const string& name, const value& v) noexcept {
        if (auto o = _as_object()) {
            o->fields.insert_or_assign(name, v);
        }
    }

    SGCL_INLINE_HOT size_t value::size() const noexcept {
        if (auto l = get_if<tracked_ptr<detail::ValueList>>(&_held)) {
            return (*l) ? (*l)->items.size() : 0;
        }
        if (auto o = get_if<tracked_ptr<detail::ValueObject>>(&_held)) {
            return (*o) ? (*o)->fields.size() : 0;
        }
        return 0;
    }

    SGCL_INLINE_HOT const value* value::find(string_view name) const noexcept {
        auto o = get_if<tracked_ptr<detail::ValueObject>>(&_held);
        if (!o || !*o) {
            return nullptr;
        }
        auto i = (*o)->fields.find(name);
        return i == (*o)->fields.end() ? nullptr : &i->second;
    }

    SGCL_INLINE_HOT const value* value::at(size_t index) const noexcept {
        auto l = get_if<tracked_ptr<detail::ValueList>>(&_held);
        if (!l || !*l || index >= (*l)->items.size()) {
            return nullptr;
        }
        return &(*l)->items[index];
    }
}

//------------------------------------------------------------------------------
// How a value is written, which is the whole of this header's claim to
// live in txt: every road below ends in detail::write_one of format.h
//------------------------------------------------------------------------------
namespace sgcl::inline v1::txt {
    namespace detail {
        // One alternative written with the specification the template
        // gave, or — where that type refuses it — with as much of it as
        // the type will take.
        //
        // A specification is read where the template is parsed, so it is
        // known to be well formed by the time anything is rendered; what
        // cannot be known there is the type it will meet, the values
        // arriving long after. {:d} over a name is that case. Refusing
        // to render the page would punish the reader for a slip of the
        // template's author, and writing nothing would lose the value
        // altogether, so the type letter is dropped and everything else
        // — the fill, the alignment, the width — is kept, which leaves
        // the column the template asked for intact and the value in it.
        template<class T>
        void write_as(format_sink& out, const T& v, const format_spec& spec,
                      std::string_view nested) noexcept(nothrow_write<T>()) {
            if (takes_one<T>(spec, nested)) {
                write_one(out, v, spec, nested);
                return;
            }
            // A value that holds nothing cannot take a specification for
            // its elements, and that is the part to give up first. The
            // type letter in front of it may be the debug form a range
            // gave its elements, and taking the letter away before the
            // nested part wrote a text inside a nested field without its
            // quotes while the text one level down kept them — the same
            // list written two ways at once.
            if (nested.data() && takes_one<T>(spec, std::string_view{})) {
                write_one(out, v, spec, std::string_view{});
                return;
            }
            format_spec plain = spec;
            plain.type = 0;
            if (!takes_one<T>(plain, nested)) {
                plain.precision = -1;
                plain.alternate = false;
                plain.zero = false;
            }
            if (!takes_one<T>(plain, nested)) {
                nested = std::string_view{};
            }
            write_one(out, v, plain, nested);
        }

        // How deep a value may be written into itself.
        //
        // The two compound alternatives hold their elements through a
        // tracked pointer, which is what lets a value be put inside
        // itself — object o; o.set("self", o) is two lines and no cast,
        // the second value sharing the pointer of the first — and then
        // the writing below does not come back. The collector is happy
        // with the cycle, that being what a collector is for; the
        // writer cannot be, having no memory of where it has already
        // been and no room to keep one.
        //
        // So it counts, and past this it writes an ellipsis and returns,
        // which keeps a page total the way every other refusal here
        // does. Sixty-four is past any data a template is written for.
        // It is not short of every stack: a level of text takes about
        // 350 bytes optimized and 1.4 KB without optimisation, so the
        // whole of it is 25 KB and 94 KB (of a thread's 128 KB). So a
        // level below the outermost one also asks the stack the thread
        // has left, and where it is under the library's reserve it is
        // the ellipsis as one past sixty-four is (DESIGN 1625).
        //
        // Only the two compound alternatives count themselves. A number
        // or a name cannot hold anything, so nothing on the common road
        // reads this at all — which is the point of keeping it here and
        // not in value::write.
        //
        // A count alone stops a ring but not its breadth: a mapping that
        // holds itself under two names was walked 2^64 times before every
        // path reached the bottom. So a level is also asked whether it is
        // one of its own ancestors, and if it is, it is the ellipsis: a
        // ring is cut where it closes, one level below the value that
        // begins it, whatever its breadth. The answer depends on the path
        // and on where the level's frame lies, never on what was written
        // before: a field with a width that runs off its room writes its
        // body again from the same frame, and the two are one text. A
        // writer that writes a value again from a deeper frame (format and
        // value::to_string write a long text twice, the second pass a call
        // deeper: detail::write_counted) writes it once more where the
        // second pass counts otherwise than the first, so its result is one
        // pass's whole text. What the ordinary value pays is a word stored
        // and a comparison with each value above it, which for data a
        // template is written for is two or three.
        inline constexpr unsigned MaxValueDepth = 64;

        SGCL_API extern thread_local constinit unsigned value_depth;

        struct ValueStep {
            SGCL_INLINE_HOT explicit ValueStep(const void* held) noexcept
            : _ok(_enter(held)) {
            }

            SGCL_INLINE_HOT ~ValueStep() {
                --value_depth;
            }

            SGCL_INLINE_HOT explicit operator bool() const noexcept {
                return _ok;
            }

        private:
            SGCL_API static bool _enter(const void* held) noexcept;

            bool _ok;
        };
    }

    // A value written by format.h itself, which is what lets a list and
    // a mapping come out in the shapes of C++23 without a line of
    // writing here: the range formatter of that header walks a
    // vector<value> and asks this of every element, and the pair
    // formatter writes a name and its value as name: value.
    //
    // It takes whatever it is given, the alternative it holds not being
    // known where a pattern is read; what the alternative will not take
    // is dealt with above, at the moment the value is in hand. It also
    // means txt::format("{}", data) writes a whole tree of values, which
    // is what a test and a line of a log want.
    template<>
    struct formatter<value> {
        SGCL_INLINE_HOT static constexpr bool takes(char) noexcept {
            return true;
        }

        SGCL_INLINE_HOT static constexpr bool takes_precision() noexcept {
            return true;
        }

        SGCL_INLINE_HOT static constexpr bool takes_nested(std::string_view) noexcept {
            return true;
        }

        SGCL_INLINE_HOT static void write(format_sink& out, const value& v, const format_spec& spec,
                          std::string_view nested) noexcept {
            v.write(out, spec, nested);
        }
    };

    // A list and a mapping written as data are values and are written as
    // values: txt::format("{}", txt::object{...}) with nothing wrapped
    template<>
    struct formatter<list> : formatter<value> {
    };

    template<>
    struct formatter<object> : formatter<value> {
    };

    //--------------------------------------------------------------------
    // The functions every template has
    //--------------------------------------------------------------------
    namespace detail {
        // The five characters that change the meaning of HTML, and only
        // those. The apostrophe goes out as &#39; rather than &apos;,
        // which HTML 4 did not have and which some readers of old still
        // do not know.
        //
        // The runs that need nothing done to them go out whole rather
        // than a character at a time, which is the lesson the literal
        // runs of a format pattern already taught: most text has no
        // angle bracket in it at all and should cost a copy.
        SGCL_API string escape_html_text(const string& text);
    }

    //--------------------------------------------------------------------
    // Reading a source into steps.
    //
    // One pass, left to right, with a stack of the blocks left open. A
    // block writes down the step that has to be told where to jump and
    // is told when the block closes, which is the usual way a one-pass
    // compiler handles a forward jump and needs nothing read twice.
    //
    // Everything that can be settled here is settled here: the shape of
    // every specification, that every name of a function is one the
    // table knows, that every block is closed, that no jump goes
    // nowhere. What is left for the render is only what depends on the
    // values, which do not exist yet. The reader is the library's
    // (detail::StencilReader, src/txt/stencil_state.h).
    //--------------------------------------------------------------------
    namespace detail {
        // stencil::parse over the source's bytes wherever they lie (a fuzz
        // harness reads them from a buffer of exactly their size): bytes are
        // the bytes of kept, and the steps keep offsets. The reader itself
        // is the library's (detail::StencilReader, src/txt/stencil_state.h)
        struct StencilParser {
            SGCL_API static expected<stencil, stencil_error> parse(const string& kept, std::string_view bytes,
                                                                   const stencil_functions& table);
        };
    }

    SGCL_INLINE_HOT expected<stencil, stencil_error> stencil::parse(const string& source,
                                                           const stencil_functions& functions) {
        return detail::StencilParser::parse(source, source.as_string_view(), functions);
    }

    //--------------------------------------------------------------------
    // Walking the steps.
    //
    // A program counter over the steps, a stack of dots — what `.` means
    // at this point — and a stack of frames for the loops that are open.
    // All three are sized before the walk starts from the depth the
    // source came to, so nothing they hold a pointer into moves and a
    // render allocates for its own bookkeeping not at all: what it
    // allocates is the page it hands back, and the values a function of
    // the pipeline makes.
    //--------------------------------------------------------------------
    namespace detail {
        struct ValueReach {
            SGCL_INLINE_HOT static const ValueList* list_of(const value& v) noexcept {
                auto l = get_if<tracked_ptr<ValueList>>(&v._held);
                return l ? l->get() : nullptr;
            }

            SGCL_INLINE_HOT static const ValueObject* object_of(const value& v) noexcept {
                auto o = get_if<tracked_ptr<ValueObject>>(&v._held);
                return o ? o->get() : nullptr;
            }

            SGCL_INLINE_HOT static ValueObject* object_of(value& v) noexcept {
                auto o = get_if<tracked_ptr<ValueObject>>(&v._held);
                return o ? o->get() : nullptr;
            }

            // value::find by a name the template keeps: its string's hash,
            // computed once and kept in its object, not the view's for
            // every row (the render's walk of a path)
            SGCL_INLINE_HOT static const value* find(const value& v, const string& name) noexcept {
                const ValueObject* o = object_of(v);
                if (!o) {
                    return nullptr;
                }
                auto i = o->fields.find(name);
                return i == o->fields.end() ? nullptr : &i->second;
            }

            // the numbers a value holds, for message_format
            SGCL_INLINE_HOT static const long long* integer_of(const value& v) noexcept {
                return get_if<long long>(&v._held);
            }

            SGCL_INLINE_HOT static const double* real_of(const value& v) noexcept {
                return get_if<double>(&v._held);
            }
        };
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::value) == 32);
    static_assert(alignof(sgcl::txt::value) == 8);
    static_assert(sizeof(sgcl::txt::list) == 32);
    static_assert(alignof(sgcl::txt::list) == 8);
    static_assert(sizeof(sgcl::txt::object) == 32);
    static_assert(alignof(sgcl::txt::object) == 8);
    static_assert(sizeof(sgcl::txt::stencil_error) == 40);
    static_assert(alignof(sgcl::txt::stencil_error) == 8);
    static_assert(sizeof(sgcl::txt::stencil_functions) == 56);
    static_assert(alignof(sgcl::txt::stencil_functions) == 8);
    static_assert(sizeof(sgcl::txt::stencil_options) == 24);
    static_assert(alignof(sgcl::txt::stencil_options) == 8);
    static_assert(sizeof(sgcl::txt::stencil) == 8);
    static_assert(alignof(sgcl::txt::stencil) == 8);
}
#endif
// ABI layout end
