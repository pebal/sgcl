//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/detail/json_out.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/encoding/detail/element_block.h>
#include <sgcl/encoding/detail/json_out.h>
#include <sgcl/encoding/detail/json_text.h>
#include <sgcl/encoding/detail/text_block.h>
#include <sgcl/encoding/error.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::encoding::detail {
    void json_relayout(TextBlock& out, std::string_view t, size_t base, uint8_t indent, bool escape_html) noexcept {
        size_t level = base;
        bool in_string = false;
        auto newline = [&] {
            out += '\n';
            out.append(level * indent, ' ');
        };
        for (size_t i = 0; i < t.size() && !out.stopped(); ++i) {
            const char c = t[i];
            if (in_string) {
                if (escape_html && (c == '<' || c == '>' || c == '&')) {
                    const char u[6] = {'\\', 'u', '0', '0', HexDigits[uint8_t(c) >> 4], HexDigits[uint8_t(c) & 15]};
                    out.append(u, 6);
                } else if (c == '\\' && i + 1 < t.size()) {
                    out += c;
                    out += t[++i];   // the escaped character: a quote here does not end the string
                } else {
                    out += c;
                    in_string = c != '"';
                }
                continue;
            }
            switch (c) {
                case '"':
                    in_string = true;
                    out += c;
                    break;
                case '{':
                case '[':
                    out += c;
                    if (i + 1 < t.size() && (t[i + 1] == '}' || t[i + 1] == ']')) {
                        out += t[++i];   // an empty one: {} and []
                    } else {
                        ++level;
                        if (indent) {
                            newline();
                        }
                    }
                    break;
                case '}':
                case ']':
                    --level;
                    if (indent) {
                        newline();
                    }
                    out += c;
                    break;
                case ',':
                    out += c;
                    if (indent) {
                        newline();
                    }
                    break;
                case ':':
                    out += c;
                    if (indent) {
                        out += ' ';
                    }
                    break;
                default:
                    out += c;
                    break;
            }
        }
    }

    void JsonOut::laid_out(std::string_view compact) noexcept {
        if (_before_value()) {
            json_relayout(_text, compact, _stack.size(), _indent, _escape_html);
            _value_done();
        }
    }

    JsonLent::JsonLent(JsonOut& out) noexcept
    : _out(out) {
        auto& pool = _pool();
        if (pool.count) {
            auto& kept = pool.slots[--pool.count];
            _out._text.lend(std::move(kept.block), kept.capacity);
            _out._stack.lend(std::move(kept.stack), kept.stack_capacity);
            kept.capacity = 0;
            kept.stack_capacity = 0;
        }
    }

    JsonLent::~JsonLent() {
        auto& pool = _pool();
        size_t capacity = 0;
        auto block = _out._text.give_back(capacity);
        size_t stack_capacity = 0;
        auto stack = _out._stack.give_back(stack_capacity);
        if (block && capacity <= KeepBytes && pool.count < KeepSlots) {
            auto& kept = pool.slots[pool.count++];
            kept.block = std::move(block);
            kept.capacity = capacity;
            if (stack_capacity * sizeof(JsonOut::Level) <= KeepBytes) {
                kept.stack = std::move(stack);
                kept.stack_capacity = kept.stack ? stack_capacity : 0;
            }
        }
    }

    auto JsonLent::_pool() noexcept -> Pool& {
        thread_local Pool pool;
        return pool;
    }
}

namespace sgcl::inline v1::encoding::detail {
    void JsonOut::report(BlockReport& r) const noexcept {
        _text.report(r);
        _stack.report(r);
    }

    void JsonOut::fail(errc code, std::string detail) noexcept {
        if (!_text.stopped()) {
            _text.stop();
            _code = code;
            _detail = std::move(detail);
        }
    }
}
