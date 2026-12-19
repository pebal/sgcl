//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/markdown.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/markdown.h>
#include <src/txt/detail/markdown.h>
#include <src/txt/detail/string_out.h>
#include <src/txt/markdown_state.h>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::txt {
    namespace detail {
        ManagedMarkdownView::node ManagedMarkdownView::previous(node n) const noexcept {
            const MarkdownNodeData* p = n->parent.get();
            if (p == nullptr || n->index == 0) {
                return nullptr;
            }
            return MarkdownBuilder::data(p->children[n->index - 1]);
        }
    }

    string markdown_node::to_html(const markdown_options& o) const {
        if (!_n) {
            return string();
        }
        detail::StringOut out;
        detail::ManagedMarkdownView view;
        detail::md::HtmlWriter<detail::ManagedMarkdownView>(view, o, out).run(_n.get());
        return out.finish();
    }
}

namespace sgcl::inline v1::txt {
    namespace detail {
        auto MarkdownBuilder::one(int i, const tracked_ptr<const MarkdownNodeData>& parent,
                                          uint32_t index) const -> tracked_ptr<MarkdownNodeData> {
            const md::Node& src = t.nodes[size_t(i)];
            auto d = make_tracked<MarkdownNodeData>();
            d->kind = src.k;
            d->align = src.align;
            d->checked = src.checked;
            d->ordered = src.ordered;
            d->tight = src.tight;
            d->header = (src.k == markdown_kind::table_row || src.k == markdown_kind::table_cell) && src.level == 1;
            d->level = src.k == markdown_kind::heading ? src.level : 0;
            d->start = src.start;
            d->index = index;
            std::string_view lit = t.literal(i);
            d->literal = lit.empty() ? string() : string(lit);
            if (src.extra >= 0) {
                const md::Extra& x = t.extras[size_t(src.extra)];
                auto extra = make_tracked<MarkdownExtraData>();
                extra->url = str(x.url);
                extra->title = str(x.title);
                extra->info = str(x.info);
                d->extra = tracked_ptr<const MarkdownExtraData>(std::move(extra));
            }
            d->parent = parent;
            size_t count = 0;
            for (int c = src.first; c >= 0; c = t.nodes[size_t(c)].next) {
                ++count;
            }
            if (count) {
                d->children = dynamic_array<markdown_node>(count);
            }
            return d;
        }

        auto MarkdownBuilder::tree(int root) const -> tracked_ptr<MarkdownNodeData> {
            tracked_ptr<MarkdownNodeData> top = one(root, tracked_ptr<const MarkdownNodeData>(), 0);
            vector<pair<int, tracked_ptr<MarkdownNodeData>>> todo;   // in managed memory, seen by the collector
            todo.push_back(pair<int, tracked_ptr<MarkdownNodeData>>(root, top));
            while (!todo.empty()) {
                int i = todo.back().first;
                tracked_ptr<MarkdownNodeData> d = todo.back().second;
                todo.pop_back();
                tracked_ptr<const MarkdownNodeData> self(d);
                uint32_t k = 0;
                for (int c = t.nodes[size_t(i)].first; c >= 0; c = t.nodes[size_t(c)].next, ++k) {
                    tracked_ptr<MarkdownNodeData> child = one(c, self, k);
                    d->children[k] = markdown_node(tracked_ptr<const MarkdownNodeData>(child));
                    todo.push_back(pair<int, tracked_ptr<MarkdownNodeData>>(c, child));
                }
            }
            return top;
        }

        auto MarkdownBuilder::parse(std::string_view text, const markdown_options& o) -> markdown_document {
            md::Tree t;
            t.nodes.reserve(text.size() / 8 + 16);
            int root = md::parse_document(t, text, o);
            MarkdownBuilder b{t};
            auto d = make_tracked<MarkdownDocData>();
            d->root = markdown_node(tracked_ptr<const MarkdownNodeData>(b.tree(root)));
            d->options = o;
            markdown_document doc;
            doc._d = tracked_ptr<const MarkdownDocData>(std::move(d));
            return doc;
        }
    }

    markdown_node markdown_document::root() const noexcept {
        return _d ? _d->root : markdown_node();
    }

    string markdown_document::to_html() const {
        return _d ? _d->root.to_html(_d->options) : string();
    }
}

namespace sgcl::inline v1::txt {
    string markdown_node::text() const {
        if (!_n) {
            return string();
        }
        detail::StringOut out;
        std::vector<const detail::MarkdownNodeData*> stack{_n.get()};
        while (!stack.empty()) {
            const detail::MarkdownNodeData* d = stack.back();
            stack.pop_back();
            switch (d->kind) {
                case markdown_kind::text:
                case markdown_kind::code:
                case markdown_kind::code_block:
                case markdown_kind::html_block:
                case markdown_kind::html_inline:
                    out.append(d->literal.as_string_view());
                    break;
                case markdown_kind::soft_break:
                case markdown_kind::line_break:
                    out.push_back('\n');
                    break;
                default:
                    break;
            }
            for (size_t k = d->children.size(); k-- > 0;) {
                stack.push_back(detail::MarkdownBuilder::data(d->children[k]));
            }
        }
        return out.finish();
    }

    markdown_document markdown_document::parse(string_view text, const markdown_options& o) {
        return detail::MarkdownBuilder::parse(text, o);
    }

    string markdown_to_html(string_view text, const markdown_options& o) {
        return detail::md::to_html(text, o);
    }
}
