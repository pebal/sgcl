//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/imap/detail/mime.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/net/imap/detail/mime.h>
#include <src/core/detail/text_simd.h>
#include <src/net/imap/detail/syntax.h>
#include <sgcl/core/detail/small_vector.h>

#include <algorithm>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::imap::detail {
    size_t header_end(std::string_view s, size_t from) noexcept {
        size_t i = from;
        if (i < s.size() && (s[i] == '\n' || (s[i] == '\r' && i + 1 < s.size() && s[i + 1] == '\n'))) {
            return s[i] == '\n' ? i + 1 : i + 2;   // an empty header
        }
        // the first LF LF or LF CR LF: the shared kernel, sixteen places a step
        const size_t end = sgcl::detail::text_simd::find_blank_line(s.data(), s.size(), i);
        return end ? end : s.size();
    }

    namespace {
        // A part's header read: its fields, type and encoding; the body's
        // place
        void part_head(std::string_view s, Part& p, size_t begin, size_t end, bool digest_child) {
            p.header_begin = begin;
            std::string_view region = s.substr(0, end);
            p.body_begin = std::min(header_end(region, begin), end);
            p.body_end = end;
            parse_fields(s.substr(begin, p.body_begin - begin), p.fields);
            if (const Field* ct = p.field("content-type")) {
                p.content_type = parse_params_field(ct->value);
                const size_t slash = p.content_type.value.find('/');
                std::string t = p.content_type.value.substr(0, slash);
                std::string sub = slash == std::string::npos ? std::string() : p.content_type.value.substr(slash + 1);
                if (!t.empty() && !sub.empty()) {
                    p.type = t;
                    p.subtype = sub;
                } else if (digest_child) {
                    p.type = "message";
                    p.subtype = "rfc822";
                }
            } else if (digest_child) {
                p.type = "message";
                p.subtype = "rfc822";
            }
            if (const Field* cte = p.field("content-transfer-encoding")) {
                p.encoding = to_lower(unfold(cte->value));
            }
        }

        // A multipart being read: where its scan of the delimiter lines
        // stands (i at the start of a line) and where its open part began
        struct MultipartScan {
            Part* part;          // a unique_ptr's object in its parent: it does not move
            size_t i;
            size_t part_start;   // npos before the first delimiter
            int depth;
            bool digest;
        };

        // The next part of the innermost multipart open, made and hung under
        // it, its bytes in [begin, end): null when every multipart open has
        // ended. The delimiter lines as RFC 2046 §5.1.1 has them, a part's
        // end before the CRLF in front of its delimiter; at most 10 000
        // parts a multipart, the last one without a closing delimiter
        // running to the body's end
        Part* next_part(std::string_view s, sgcl::detail::SmallVector<MultipartScan, 8>& open, size_t& begin, size_t& end, bool& digest, int& depth) {
            while (!open.empty()) {
                MultipartScan& m = open[open.size() - 1];
                Part& p = *m.part;
                const std::string& boundary = *p.content_type.find("boundary");
                while (m.i < p.body_end) {
                    size_t eol = s.find('\n', m.i);
                    if (eol == std::string_view::npos || eol >= p.body_end) {
                        eol = p.body_end;
                    }
                    std::string_view line = s.substr(m.i, eol - m.i);
                    const size_t line_at = m.i;
                    m.i = eol + 1;
                    if (line.size() < boundary.size() + 2 || line[0] != '-' || line[1] != '-' || line.compare(2, boundary.size(), boundary) != 0) {
                        continue;
                    }
                    std::string_view tail = line.substr(boundary.size() + 2);
                    bool close = tail.size() >= 2 && tail[0] == '-' && tail[1] == '-';
                    std::string_view rest = close ? tail.substr(2) : tail;
                    bool blank = true;
                    for (char c : rest) {
                        blank &= c == ' ' || c == '\t' || c == '\r';
                    }
                    if (!blank) {
                        continue;
                    }
                    const size_t part_start = m.part_start;
                    m.part_start = eol < p.body_end ? eol + 1 : p.body_end;
                    if (part_start == std::string_view::npos) {
                        if (close) {
                            m.i = p.body_end;
                            m.part_start = std::string_view::npos;
                        }
                        continue;
                    }
                    // the part ends before the CRLF in front of this line
                    size_t part_end = line_at;
                    if (part_end > part_start && s[part_end - 1] == '\n') {
                        --part_end;
                        if (part_end > part_start && s[part_end - 1] == '\r') {
                            --part_end;
                        }
                    }
                    p.children.push_back(std::make_unique<Part>());
                    Part* child = p.children.back().get();
                    begin = part_start;
                    end = part_end;
                    digest = m.digest;
                    depth = m.depth + 1;
                    if (close || p.children.size() > 10000) {
                        open.resize(open.size() - 1);   // its last part
                    }
                    return child;
                }
                const MultipartScan last = m;
                open.resize(open.size() - 1);
                if (last.part_start != std::string_view::npos && last.part_start <= p.body_end) {
                    // no closing delimiter: the last part runs to the end
                    p.children.push_back(std::make_unique<Part>());
                    begin = last.part_start;
                    end = p.body_end;
                    digest = last.digest;
                    depth = last.depth + 1;
                    return p.children.back().get();
                }
            }
            return nullptr;
        }
    }

    // A part and the parts under it, 40 levels deep (a part deeper has its
    // header and no parts): a loop over the multiparts open, not a call a
    // level (DESIGN 545, 1213); a frame is a multipart's scan
    void parse_part(std::string_view s, Part& root, size_t begin, size_t end, bool digest_child, int depth) {
        sgcl::detail::SmallVector<MultipartScan, 8> open;
        Part* p = &root;
        while (p) {
            // p, and the message it holds, and its message...
            for (;;) {
                part_head(s, *p, begin, end, digest_child);
                if (depth > 40) {
                    break;
                }
                if (p->multipart()) {
                    const std::string* boundary = p->content_type.find("boundary");
                    if (boundary && !boundary->empty() && boundary->size() <= 200) {
                        open.push_back({p, p->body_begin, std::string_view::npos, depth, p->subtype == "digest"});
                    }
                    break;
                }
                if (p->type != "message" || (p->subtype != "rfc822" && p->subtype != "global")) {
                    break;
                }
                p->children.push_back(std::make_unique<Part>());
                Part* inner = p->children.back().get();
                inner->is_message = true;
                begin = p->body_begin;
                end = p->body_end;
                digest_child = false;
                ++depth;
                p = inner;
            }
            p = next_part(s, open, begin, end, digest_child, depth);
        }
    }
}
