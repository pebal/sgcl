//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/field_list.h>
#include <sgcl/encoding/error.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/status.h>
#include <sgcl/net/url.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/mapper.h>
#include <sgcl/encoding/json.h>

#include <cstdint>
#include <string>
#include <string_view>

// The binding of a server's requests to the program's types and of its
// values to responses (Gin's binding, FastAPI's models): request::json<T>,
// form<T>, query<T> and response_writer::json, through describe
// (core/field_list.h) or a mapper (core/mapper.h).
namespace sgcl::inline v1::net::http {
    namespace detail {
        // The body read to its end, at most max bytes: body_too_large past
        // them (at once for a Content-Length past them)
        SGCL_API async::task<expected<string, io::error>> body_within(request r, uint64_t max) noexcept;

        inline io::error bind_error(encoding::errc e, const char* what, std::string_view field, const std::string& detail) noexcept {
            return io::error(encoding::make_error_code(e), string(std::string("decode ") + what), string("/" + std::string(field) + (detail.empty() ? "" : ": " + detail)));
        }

        // The values of one name read into a sequence or a set: the pairs
        // of the name walked in place, none copied
        struct BindValues {
            const net::query_params* params;
            const string* name;
            const pair<string, string>* at;    // the pair whose value is next, or the end
            const pair<string, string>* end;
            const pair<string, string>* last = nullptr;   // the value read last, for the error
            const sgcl::detail::MapperTable* list;
            const sgcl::detail::MapperEntry* field;
            const sgcl::detail::ValueOps* element;
            const sgcl::detail::MapperTable* view;
            int failed = 0;

            SGCL_API void skip() noexcept;
        };

        // A value of one name into an entry's value (p, ops): a sequence or
        // a set from every value of the name, else from the first; bad the
        // pair whose value failed. 0 done, else what set_value_text says
        SGCL_API int bind_value(void* p, const sgcl::detail::ValueOps* ops, const net::query_params& params, const string& name, const pair<string, string>* found,
                                const pair<string, string>* last, const sgcl::detail::MapperTable& list, const sgcl::detail::MapperEntry& f,
                                const sgcl::detail::MapperTable* view, const pair<string, string>*& bad);

        // A T's fields set from parameters of names (a form's, a query's),
        // through the view of the call when it gives one
        template<class T>
        expected<T, io::error> bind_params(const net::query_params& p, const char* what, sgcl::detail::CallView call = {}) {
            static_assert(std::is_default_constructible_v<T>, "form<T>, query<T>: T needs a default constructor");
            using namespace sgcl::detail;
            T value{};
            field_list fields;
            const MapperTable* t = call.table ? call.table : value_ops<T>()->default_view ? value_ops<T>()->default_view(std::addressof(value), &fields) : nullptr;
            if (!t) {
                return unexpected(bind_error(encoding::errc::unsupported_value, what, "", no_view_message(value_ops<T>())));
            }
            const pair<string, string>* const first = p.size() ? &*p.begin() : nullptr;
            const pair<string, string>* const last = first ? first + p.size() : nullptr;
            for (auto& f : *t) {
                if (f.flags & NoSet) {
                    continue;
                }
                const string name(f.name);
                const pair<string, string>* found = first;
                while (found != last && found->first != name) {
                    ++found;
                }
                if (found == last) {
                    if (f.flags & Required) {
                        return unexpected(bind_error(encoding::errc::missing_field, what, f.name, std::string()));
                    }
                    continue;
                }
                // the view of a record type's value: its entry's, else the call's
                const MapperTable* view = (f.flags & Viewed) ? t->accessors[f.accessor - 1].view : call.table;
                const pair<string, string>* bad = found;
                int s = 0;
                const ValueOps* failed_ops = f.ops;
                if (!(f.flags & SetsThrough)) [[likely]] {
                    s = bind_value(f.at(std::addressof(value)), f.ops, p, name, found, last, *t, f, view, bad);
                } else {
                    std::string refused;
                    auto fill = [&](void* v, const ValueOps* o) -> bool {
                        failed_ops = o;
                        s = bind_value(v, o, p, name, found, last, *t, f, view, bad);
                        return s == 0;
                    };
                    if (fill_entry(*t, f, std::addressof(value), fill, refused) == SetRefused) {
                        return unexpected(bind_error(encoding::errc::invalid_value, what, f.name, refused.empty() ? std::string("the value was refused") : refused));
                    }
                }
                if (s) {
                    const bool many = failed_ops->kind == ValueKind::sequence || failed_ops->kind == ValueKind::set;
                    return unexpected(bind_error(s == 2 ? encoding::errc::out_of_range : s == 3 ? encoding::errc::unsupported_value : encoding::errc::type_mismatch, what, f.name,
                                                 s == 3 ? std::string("a field a parameter has no text for")
                                                        : "\"" + std::string(bad->second.as_string_view().substr(0, 40)) + "\"" + (many ? std::string() : std::string(" is not ") + failed_ops->name)));
                }
            }
            return value;
        }

        template<class T>
        inline async::task<expected<T, io::error>> json_body(request r, uint64_t max) noexcept {
            const auto n = r.content_length();
            if (n && *n > max) {
                co_return unexpected(net::detail::net_error(net::errc::body_too_large, "read body", string(std::to_string(*n) + " bytes, past " + std::to_string(max))));
            }
            // its length known: read straight into a string of its size, a frame fewer
            auto text = n ? co_await r.async_text() : co_await body_within(r, max);
            if (!text) {
                co_return unexpected(text.error());
            }
            auto v = encoding::json::parse<T>(*text);
            if (!v) {
                const auto& e = v.error();
                co_return unexpected(io::error(encoding::make_error_code(e.code()), string("decode json"), e.path().empty() ? string("body") : e.path()));
            }
            co_return std::move(*v);
        }

        template<class T>
        inline async::task<expected<T, io::error>> json_body(request r, uint64_t max, mapper<T> m) noexcept {
            const auto n = r.content_length();
            if (n && *n > max) {
                co_return unexpected(net::detail::net_error(net::errc::body_too_large, "read body", string(std::to_string(*n) + " bytes, past " + std::to_string(max))));
            }
            // its length known: read straight into a string of its size, a frame fewer
            auto text = n ? co_await r.async_text() : co_await body_within(r, max);
            if (!text) {
                co_return unexpected(text.error());
            }
            auto v = encoding::json::parse(*text, m);
            if (!v) {
                const auto& e = v.error();
                co_return unexpected(io::error(encoding::make_error_code(e.code()), string("decode json"), e.path().empty() ? string("body") : e.path()));
            }
            co_return std::move(*v);
        }

        template<class T>
        inline async::task<expected<T, io::error>> form_body(request r) noexcept {
            auto p = co_await r.async_form();
            if (!p) {
                co_return unexpected(p.error());
            }
            co_return bind_params<T>(*p, "form");
        }

        template<class T>
        inline async::task<expected<T, io::error>> form_body(request r, mapper<T> m) noexcept {
            auto p = co_await r.async_form();
            if (!p) {
                co_return unexpected(p.error());
            }
            co_return bind_params<T>(*p, "form", sgcl::detail::MapperAccess::call(m));
        }
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, io::error> request::json(uint64_t max_bytes) const {
        return detail::json_body<T>(*this, max_bytes).wait();
    }

    template<class T>
    SGCL_INLINE_HOT async::task<expected<T, io::error>> request::async_json(uint64_t max_bytes) const noexcept {
        return detail::json_body<T>(*this, max_bytes);
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, io::error> request::form() const {
        return detail::form_body<T>(*this).wait();
    }

    template<class T>
    SGCL_INLINE_HOT async::task<expected<T, io::error>> request::async_form() const noexcept {
        return detail::form_body<T>(*this);
    }

    template<class T>
    expected<T, io::error> request::query() const {
        const net::url u = url();
        return detail::bind_params<T>(u.query_params(), "query");
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, io::error> request::json(const mapper<T>& m, uint64_t max_bytes) const {
        return detail::json_body<T>(*this, max_bytes, m).wait();
    }

    template<class T>
    SGCL_INLINE_HOT async::task<expected<T, io::error>> request::async_json(mapper<T> m, uint64_t max_bytes) const noexcept {
        return detail::json_body<T>(*this, max_bytes, std::move(m));
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, io::error> request::form(const mapper<T>& m) const {
        return detail::form_body<T>(*this, m).wait();
    }

    template<class T>
    SGCL_INLINE_HOT async::task<expected<T, io::error>> request::async_form(mapper<T> m) const noexcept {
        return detail::form_body<T>(*this, std::move(m));
    }

    template<class T>
    expected<T, io::error> request::query(const mapper<T>& m) const {
        const net::url u = url();
        return detail::bind_params<T>(u.query_params(), "query", sgcl::detail::MapperAccess::call(m));
    }

    template<class V, class T>
    expected<void, io::error> response_writer::json(const V& value, const mapper_view<T>& view, int code) {
        _check_status(code);   // a mistake of the program throws whatever the writer's state
        if (auto held = detail::WriterAccess::held_error(*this); !held) {
            return held;   // a writer that takes no more writes: what write would refuse with, the value not encoded
        }
        auto text = encoding::json::stringify(value, view);
        if (!text) {
            error(status::internal_server_error);
            const auto& e = text.error();
            return unexpected(io::error(encoding::make_error_code(e.code()), string("encode json"), e.path().empty() ? string("value") : e.path()));
        }
        set_status(code);
        detail::WriterAccess::json_head(*this);
        if (auto n = write(*text); !n) {
            return unexpected(n.error());
        }
        return {};
    }

    template<class T>
    expected<void, io::error> response_writer::json(const T& value, int code) {
        _check_status(code);   // a mistake of the program throws whatever the writer's state
        if (auto held = detail::WriterAccess::held_error(*this); !held) {
            return held;   // a writer that takes no more writes: what write would refuse with, the value not encoded
        }
        auto text = encoding::json::stringify(value);
        if (!text) {
            error(status::internal_server_error);
            const auto& e = text.error();
            return unexpected(io::error(encoding::make_error_code(e.code()), string("encode json"), e.path().empty() ? string("value") : e.path()));
        }
        set_status(code);
        detail::WriterAccess::json_head(*this);
        if (auto n = write(*text); !n) {
            return unexpected(n.error());
        }
        return {};
    }
}
