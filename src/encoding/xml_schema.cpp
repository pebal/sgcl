//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// xml_schema: the compiled set's handle (detail/xsd_compile.cpp compiles,
// detail/xsd_validate.cpp validates), and its model for tools.
#include <src/encoding/xml_schema_state.h>

#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/encoding/xml_schema.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/virtual_fs.h>
#include <src/encoding/detail/xsd_compile.h>
#include <src/encoding/detail/xsd_model.h>
#include <src/encoding/detail/xsd_types.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace {
        using namespace detail;

        expected<xml_schema, xml_schema::error> refused(const std::string& what) {
            xml_schema::error e(errc::invalid_value, 0, string(what));
            detail::ErrorAccess::without_place(e);   // of the schema's components, not of a place in a text
            return unexpected(std::move(e));
        }
    }

    xml_schema::xml_schema() noexcept = default;

    xml_schema::xml_schema(tracked_ptr<const State> s) noexcept
    : _s(std::move(s)) {
    }

    // A set compiled into a state of its own; the handle made by the members,
    // where the private constructor is reachable
#define SGCL_XSD_MAKE(sources, o)                                         \
    auto state = make_tracked<State>();                                   \
    if (std::string e = xsd_compile(sources, o, *state); !e.empty()) {    \
        return refused(e);                                                \
    }                                                                     \
    return xml_schema(tracked_ptr<const State>(std::move(state)))

    expected<xml_schema, xml_schema::error> xml_schema::parse(string_view text, const schema_options& o) {
        std::vector<XsdSource> sources{XsdSource{std::string(text), std::string()}};
        SGCL_XSD_MAKE(sources, o);
    }

    expected<xml_schema, xml_schema::error> xml_schema::parse_all(const vector<string>& texts, const schema_options& o) {
        std::vector<XsdSource> sources;
        for (auto& t : texts) sources.push_back(XsdSource{std::string(t.as_string_view()), std::string()});
        SGCL_XSD_MAKE(sources, o);
    }

    expected<xml_schema, xml_schema::error> xml_schema::load(const io::fs& tree, const string& name, const schema_options& o) {
        auto text = tree.read_text(name);
        if (!text) {
            return unexpected(error(text.error(), 0));
        }
        schema_options with = o;
        if (!with.resolve) with.resolve = tree;
        std::vector<XsdSource> sources{XsdSource{std::string(text->as_string_view()), std::string(name.as_string_view())}};
        SGCL_XSD_MAKE(sources, with);
    }

#undef SGCL_XSD_MAKE

    xml_schema::xml_schema(string_view text) {
        _s = parse(text).value()._s;   // bad_expected_access<encoding::error> with parse's error (RULES 4 "Literals construct")
    }

    namespace {
        expected<void, vector<schema_violation>> verdict(vector<schema_violation>& out) {
            if (out.empty()) return {};
            return unexpected(std::move(out));
        }

        void undeclared(vector<schema_violation>& out) {
            schema_violation v;
            v.path = "/";
            v.message = "the schema set is empty: it declares no element";
            out.push_back(std::move(v));
        }
    }

    expected<void, vector<schema_violation>> xml_schema::validate(const xml& document, const validate_options& o) const {
        vector<schema_violation> out;
        if (!_s) {
            undeclared(out);
        } else {
            xsd_validate_tree(*_s, document, o, out);
        }
        return verdict(out);
    }

    expected<void, vector<schema_violation>> xml_schema::validate(const string& text, const validate_options& o) const {
        vector<schema_violation> out;
        if (!_s) {
            undeclared(out);
        } else {
            xsd_validate_text(*_s, text, o, out);
        }
        return verdict(out);
    }

    expected<void, vector<schema_violation>> xml_schema::validate(const io::reader& in, const validate_options& o) const {
        vector<schema_violation> out;
        if (!_s) {
            undeclared(out);
        } else {
            xsd_validate_stream(*_s, in, o, out);
        }
        return verdict(out);
    }

    // ---- the model

    namespace {
        string name_of(const XsdSchema& s, int32_t type) {
            return string(xsd_type_name(s, type));
        }

        // A particle's model, built with an explicit stack; a named group is
        // written out once a model, by its name after that (sharing would
        // otherwise make the model as large as every path through it)
        schema_particle particle_model(const XsdSchema& s, int32_t root) {
            struct Frame {
                int32_t p;
                size_t next;
                schema_particle node;
            };
            std::vector<int32_t> written;
            auto head = [&](int32_t p, bool& expand) {
                const XsdParticle& q = s.particles[size_t(p)];
                schema_particle out;
                switch (q.kind) {
                    case XsdParticle::Kind::element: out.kind = schema_particle::term::element; out.element = string(s.elements[size_t(q.element)].name.key()); break;
                    case XsdParticle::Kind::sequence: out.kind = schema_particle::term::sequence; break;
                    case XsdParticle::Kind::choice: out.kind = schema_particle::term::choice; break;
                    case XsdParticle::Kind::all: out.kind = schema_particle::term::all; break;
                    case XsdParticle::Kind::any: out.kind = schema_particle::term::any; out.element = string(s.wildcards[size_t(q.wildcard)].describe()); break;
                }
                out.min = q.min;
                out.max = q.max;
                expand = !q.children.empty();
                if (!q.group.empty()) {
                    out.element = string(q.group);
                    if (std::find(written.begin(), written.end(), p) != written.end()) {
                        expand = false;
                    } else {
                        written.push_back(p);
                    }
                }
                return out;
            };
            bool expand;
            vector<Frame> stack;   // the nodes hold handles: a managed vector
            stack.push_back(Frame{root, 0, head(root, expand)});
            if (!expand) return std::move(stack.back().node);
            while (true) {
                Frame& f = stack.back();
                const XsdParticle& q = s.particles[size_t(f.p)];
                if (f.next < q.children.size()) {
                    int32_t c = q.children[f.next++];
                    schema_particle n = head(c, expand);
                    if (expand) {
                        stack.push_back(Frame{c, 0, std::move(n)});
                    } else {
                        f.node.children.push_back(std::move(n));
                    }
                    continue;
                }
                if (stack.size() == 1) return std::move(f.node);
                schema_particle done = std::move(f.node);
                stack.pop_back();
                stack.back().node.children.push_back(std::move(done));
            }
        }

        void facets_model(const XsdSchema& s, int32_t t, schema_type& out) {
            const XsdType& ty = s.types[size_t(t)];
            if (ty.facets >= 0) {
                const XsdFacets& f = s.facets[size_t(ty.facets)];
                if (f.enumeration >= 0) {
                    for (auto& e : s.enumerations[size_t(f.enumeration)].texts) out.enumeration.push_back(string(e));
                }
                // every step's patterns, the bases' first
                std::vector<int32_t> steps;
                for (int32_t st = f.patterns; st >= 0; st = s.pattern_steps[size_t(st)].parent) steps.push_back(st);
                for (size_t k = steps.size(); k-- > 0;) {
                    for (auto& p : s.pattern_steps[size_t(steps[k])].texts) out.patterns.push_back(string(p));
                }
                if (f.length) out.length = *f.length;
                if (f.min_length) out.min_length = *f.min_length;
                if (f.max_length) out.max_length = *f.max_length;
                optional<string>* bounds[4] = {&out.min_inclusive, &out.min_exclusive, &out.max_inclusive, &out.max_exclusive};
                for (int k = 0; k < 4; ++k) {
                    if (f.bounds[k] >= 0) *bounds[k] = string(s.bounds[size_t(f.bounds[k])].text);
                }
                if (f.total_digits) out.total_digits = *f.total_digits;
                if (f.fraction_digits) out.fraction_digits = *f.fraction_digits;
            }
            if (ty.variety == XsdVariety::list) out.item_type = name_of(s, ty.item);
            if (ty.variety == XsdVariety::union_) {
                for (int32_t m : ty.members) out.member_types.push_back(name_of(s, m));
            }
        }
    }

    vector<schema_element> xml_schema::elements() const {
        vector<schema_element> out;
        if (!_s) return out;
        const XsdSchema& s = _s->s;
        for (auto& e : s.elements) {
            if (!e.global) continue;
            schema_element m;
            m.namespace_uri = string(e.name.ns);
            m.name = string(e.name.local);
            m.type = name_of(s, e.type);
            m.nillable = e.nillable;
            m.abstract = e.abstract;
            if (e.head >= 0) m.substitution_group = string(s.elements[size_t(e.head)].name.key());
            out.push_back(std::move(m));
        }
        return out;
    }

    optional<schema_type> xml_schema::type(const string& namespace_uri, const string& name) const {
        if (!_s) return nullopt;
        const XsdSchema& s = _s->s;
        XsdName n{std::string(namespace_uri.as_string_view()), std::string(name.as_string_view())};
        auto it = s.global_types.find(n.key());
        if (it == s.global_types.end()) return nullopt;
        int32_t t = it->second;
        const XsdType& ty = s.types[size_t(t)];
        schema_type out;
        out.namespace_uri = namespace_uri;
        out.name = name;
        out.base = ty.base >= 0 && ty.base != t ? name_of(s, ty.base) : string();
        if (ty.simple) {
            out.kind = schema_type::variety::simple;
            facets_model(s, t, out);
        } else {
            switch (ty.content) {
                case XsdContent::simple: out.kind = schema_type::variety::complex_simple_content; break;
                case XsdContent::element_only: out.kind = schema_type::variety::complex_element_only; break;
                case XsdContent::mixed: out.kind = schema_type::variety::complex_mixed; break;
                case XsdContent::empty: out.kind = schema_type::variety::complex_empty; break;
            }
            if (ty.content == XsdContent::simple && ty.simple_type >= 0) facets_model(s, ty.simple_type, out);
            if (ty.particle >= 0) out.content = particle_model(s, ty.particle);
            for (auto& u : ty.attributes) {
                const XsdAttribute& a = s.attributes[size_t(u.attribute)];
                schema_attribute m;
                m.namespace_uri = string(a.name.ns);
                m.name = string(a.name.local);
                m.type = name_of(s, a.type);
                m.required = u.required;
                if (u.value >= 0) {
                    if (u.fixed) {
                        m.fixed = string(s.texts[size_t(u.value)]);
                    } else {
                        m.default_value = string(s.texts[size_t(u.value)]);
                    }
                }
                out.attributes.push_back(std::move(m));
            }
        }
        return out;
    }

    string xml_schema::target_namespace() const {
        return _s ? string(_s->s.target_namespace) : string();
    }
}
