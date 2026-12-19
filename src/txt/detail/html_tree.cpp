//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/txt/detail/html_tree.h, the library's own header (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/work_budget.h>
#include <src/core/detail/text_simd.h>
#include <src/txt/detail/html_tokenizer.h>
#include <src/txt/detail/html_tree.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::txt::detail::html {
    void OpenStack::insert_at(size_t k, int i) {
        Entry e = make(i);
        edit_from(k, [&](std::vector<Entry>& above) {
            above.insert(above.begin(), e);
        });
    }

    void OpenStack::set(size_t k, int i) {
        Entry e = make(i);
        edit_from(k, [&](std::vector<Entry>& above) {
            above[0] = e;
        });
    }

    void OpenStack::_push(Entry e) {
        const size_t k = _v.size();
        Node& x = _t.nodes[size_t(e.node)];
        e.prev_same = _top[e.key];
        _top[e.key] = int(k);
        e.prev_at = x.at;
        x.at = int(k);
        ++x.open;
        for (int c = 0; c < Categories; ++c) {
            e.below[c] = (e.flags >> c & 1) ? int(k) : k ? _v[k - 1].below[c] : -1;
        }
        _v.push_back(e);
    }

    TreeBuilder::TreeBuilder(std::string_view input, bool scripting, bool collect_errors)
    : _tok(input, collect_errors ? &_tree.errors : nullptr)
    , _scripting(scripting)
    , _collect(collect_errors) {
        _tree.nodes.push_back(Node());
        _tree.nodes[0].kind = KDocument;
        // the work the standard's algorithm may do beyond a walk of the
        // text, proportional to it: the bytes of the elements the list of
        // active formatting elements makes again (reconstruct_formatting,
        // the adoption agency), 16 a byte of the text and 64 KiB (close-txt
        // T2: 64 steps a byte at 64 an element let 2 KB make 15 MB of
        // nodes), and the entries the adoption agency moves in the middle of
        // the stack. A document of practice spends a small part of either
        _remake = sgcl::detail::WorkBudget(uint64_t(input.size()) * RemadeBytesPerByte + RemadeBytesFloor);
        _shift_budget = std::max(input.size() * 8, size_t(1) << 20);
    }
}

namespace sgcl::inline v1::txt::detail::html {
    auto TreeBuilder::parse_fragment(std::string_view context, uint8_t context_ns) -> Tree {
        int ctx = new_node(KElement);
        _tree.nodes[ctx].name = _tree.names.intern(context);
        _tree.nodes[ctx].ns = context_ns;
        _context = ctx;
        if (context_ns == NsHtml) {
            if (one_of(context, {"title", "textarea"})) {
                _tok.state = SRcdata;
            } else if (one_of(context, {"style", "xmp", "iframe", "noembed", "noframes"})
                       || (context == "noscript" && _scripting)) {
                _tok.state = SRawtext;
            } else if (context == "script") {
                _tok.state = SScriptData;
            } else if (context == "plaintext") {
                _tok.state = SPlaintext;
            }
        }
        int root = new_node(KElement);
        _tree.nodes[root].name = _tree.names.intern("html");
        append(_tree.document, root);
        _open.push_back(root);
        if (context_ns == NsHtml && context == "template") {
            _template_modes.push_back(MInTemplate);
        }
        _tok.last_start_tag = std::string(context);
        reset_mode();
        // the nearest form ancestor of the context: none here (the context has no parent)
        _tree.fragment_root = root;
        run();
        return std::move(_tree);
    }

    void TreeBuilder::insert_before(int parent, int child, int ref) {
        if (ref < 0) {
            append(parent, child);
            return;
        }
        Node& c = n(child);
        c.parent = parent;
        c.next = ref;
        c.prev = n(ref).prev;
        if (c.prev >= 0) {
            n(c.prev).next = child;
        } else {
            n(parent).first = child;
        }
        n(ref).prev = child;
    }

    void TreeBuilder::detach(int child) {
        Node& c = n(child);
        if (c.parent < 0) {
            return;
        }
        if (c.prev >= 0) {
            n(c.prev).next = c.next;
        } else {
            n(c.parent).first = c.next;
        }
        if (c.next >= 0) {
            n(c.next).prev = c.prev;
        } else {
            n(c.parent).last = c.prev;
        }
        c.parent = c.prev = c.next = -1;
    }

    int TreeBuilder::adjusted_current() noexcept {
        if (_context >= 0 && _open.size() == 1) {
            return _context;
        }
        return current();
    }

    bool TreeBuilder::heading_in_scope() noexcept {
        int m = -1;
        for (std::string_view h : {"h1", "h2", "h3", "h4", "h5", "h6"}) {
            m = std::max(m, _open.top(h));
        }
        return m >= 0 && m >= _open.top_of(OpenStack::CatScope);
    }

    void TreeBuilder::pop_until(std::string_view name) {
        while (!_open.empty()) {
            int i = _open.back();
            _open.pop_back();
            if (is(i, name)) {
                return;
            }
        }
    }

    void TreeBuilder::pop_until_heading() {
        while (!_open.empty()) {
            int i = _open.back();
            _open.pop_back();
            if (is_html(i) && one_of(n(i).name, {"h1", "h2", "h3", "h4", "h5", "h6"})) {
                return;
            }
        }
    }

    void TreeBuilder::generate_implied(std::string_view except) {
        while (!_open.empty()) {
            int i = _open.back();
            if (is_html(i) && one_of(n(i).name, {"dd", "dt", "li", "optgroup", "option", "p", "rb", "rp", "rt", "rtc"})
                && n(i).name != except) {
                _open.pop_back();
            } else {
                return;
            }
        }
    }

    void TreeBuilder::generate_implied_thoroughly() {
        while (!_open.empty()) {
            int i = _open.back();
            if (is_html(i) && one_of(n(i).name, {"caption", "colgroup", "dd", "dt", "li", "optgroup", "option", "p",
                                                 "rb", "rp", "rt", "rtc", "tbody", "td", "tfoot", "th", "thead", "tr"})) {
                _open.pop_back();
            } else {
                return;
            }
        }
    }

    void TreeBuilder::close_p() {
        generate_implied("p");
        if (!is(current(), "p")) {
            error("unexpected-end-tag");
        }
        pop_until("p");
    }

    auto TreeBuilder::appropriate_place(int override_target) -> Place {
        int target = override_target >= 0 ? override_target : current();
        Place p{target, -1};
        if (_foster && is_html(target) && one_of(n(target).name, {"table", "tbody", "tfoot", "thead", "tr"})) {
            int at_template = _open.top("template"), at_table = _open.top("table");
            int last_template = at_template >= 0 ? _open[size_t(at_template)] : -1;
            int last_table = at_table >= 0 ? _open[size_t(at_table)] : -1;
            size_t t_at = size_t(std::max(at_template, 0)), tb_at = size_t(std::max(at_table, 0));
            if (last_template >= 0 && (last_table < 0 || t_at > tb_at)) {
                p = Place{n(last_template).content, -1};
            } else if (last_table < 0) {
                p = Place{_open[0], -1};
            } else if (n(last_table).parent >= 0) {
                p = Place{n(last_table).parent, last_table};
            } else {
                p = Place{_open[tb_at - 1], -1};
            }
        }
        if (is(p.parent, "template")) {
            p = Place{n(p.parent).content, -1};
        }
        return p;
    }

    void TreeBuilder::adjust_svg_name(std::string& name) {
            static constexpr std::string_view pairs[][2] = {
                {"altglyph", "altGlyph"}, {"altglyphdef", "altGlyphDef"}, {"altglyphitem", "altGlyphItem"},
                {"animatecolor", "animateColor"}, {"animatemotion", "animateMotion"},
                {"animatetransform", "animateTransform"}, {"clippath", "clipPath"}, {"feblend", "feBlend"},
                {"fecolormatrix", "feColorMatrix"}, {"fecomponenttransfer", "feComponentTransfer"},
                {"fecomposite", "feComposite"}, {"feconvolvematrix", "feConvolveMatrix"},
                {"fediffuselighting", "feDiffuseLighting"}, {"fedisplacementmap", "feDisplacementMap"},
                {"fedistantlight", "feDistantLight"}, {"fedropshadow", "feDropShadow"}, {"feflood", "feFlood"},
                {"fefunca", "feFuncA"}, {"fefuncb", "feFuncB"}, {"fefuncg", "feFuncG"}, {"fefuncr", "feFuncR"},
                {"fegaussianblur", "feGaussianBlur"}, {"feimage", "feImage"}, {"femerge", "feMerge"},
                {"femergenode", "feMergeNode"}, {"femorphology", "feMorphology"}, {"feoffset", "feOffset"},
                {"fepointlight", "fePointLight"}, {"fespecularlighting", "feSpecularLighting"},
                {"fespotlight", "feSpotLight"}, {"fetile", "feTile"}, {"feturbulence", "feTurbulence"},
                {"foreignobject", "foreignObject"}, {"glyphref", "glyphRef"}, {"lineargradient", "linearGradient"},
                {"radialgradient", "radialGradient"}, {"textpath", "textPath"},
            };
            for (const auto& p : pairs) {
                if (name == p[0]) {
                    name = std::string(p[1]);
                    return;
                }
            }
        }

    void TreeBuilder::adjust_svg_attrs(std::vector<Attr>& attrs) {
        static constexpr std::string_view pairs[][2] = {
            {"attributename", "attributeName"}, {"attributetype", "attributeType"}, {"basefrequency", "baseFrequency"},
            {"baseprofile", "baseProfile"}, {"calcmode", "calcMode"}, {"clippathunits", "clipPathUnits"},
            {"diffuseconstant", "diffuseConstant"}, {"edgemode", "edgeMode"}, {"filterunits", "filterUnits"},
            {"glyphref", "glyphRef"}, {"gradienttransform", "gradientTransform"}, {"gradientunits", "gradientUnits"},
            {"kernelmatrix", "kernelMatrix"}, {"kernelunitlength", "kernelUnitLength"}, {"keypoints", "keyPoints"},
            {"keysplines", "keySplines"}, {"keytimes", "keyTimes"}, {"lengthadjust", "lengthAdjust"},
            {"limitingconeangle", "limitingConeAngle"}, {"markerheight", "markerHeight"},
            {"markerunits", "markerUnits"}, {"markerwidth", "markerWidth"}, {"maskcontentunits", "maskContentUnits"},
            {"maskunits", "maskUnits"}, {"numoctaves", "numOctaves"}, {"pathlength", "pathLength"},
            {"patterncontentunits", "patternContentUnits"}, {"patterntransform", "patternTransform"},
            {"patternunits", "patternUnits"}, {"pointsatx", "pointsAtX"}, {"pointsaty", "pointsAtY"},
            {"pointsatz", "pointsAtZ"}, {"preservealpha", "preserveAlpha"},
            {"preserveaspectratio", "preserveAspectRatio"}, {"primitiveunits", "primitiveUnits"},
            {"refx", "refX"}, {"refy", "refY"}, {"repeatcount", "repeatCount"}, {"repeatdur", "repeatDur"},
            {"requiredextensions", "requiredExtensions"}, {"requiredfeatures", "requiredFeatures"},
            {"specularconstant", "specularConstant"}, {"specularexponent", "specularExponent"},
            {"spreadmethod", "spreadMethod"}, {"startoffset", "startOffset"}, {"stddeviation", "stdDeviation"},
            {"stitchtiles", "stitchTiles"}, {"surfacescale", "surfaceScale"}, {"systemlanguage", "systemLanguage"},
            {"tablevalues", "tableValues"}, {"targetx", "targetX"}, {"targety", "targetY"},
            {"textlength", "textLength"}, {"viewbox", "viewBox"}, {"viewtarget", "viewTarget"},
            {"xchannelselector", "xChannelSelector"}, {"ychannelselector", "yChannelSelector"},
            {"zoomandpan", "zoomAndPan"},
        };
        for (Attr& a : attrs) {
            for (const auto& p : pairs) {
                if (a.name == p[0]) {
                    a.name = std::string(p[1]);
                    break;
                }
            }
        }
    }

    void TreeBuilder::adjust_math_attrs(std::vector<Attr>& attrs) {
        for (Attr& a : attrs) {
            if (a.name == "definitionurl") {
                a.name = "definitionURL";
            }
        }
    }

    int TreeBuilder::create_element(const Token& t, uint8_t ns) {
        int e = new_node(KElement);
        n(e).ns = ns;
        n(e).name = _tree.names.intern(t.name);
        n(e).attrs = t.attrs;
        if (ns == NsHtml && t.name == "template") {
            int frag = new_node(KFragment);
            n(e).content = frag;
        }
        return e;
    }

    int TreeBuilder::insert_element(const Token& t, uint8_t ns) {
        Place p = appropriate_place();
        int e = create_element(t, ns);
        insert_before(p.parent, e, p.before);
        _open.push_back(e);
        return e;
    }

    int TreeBuilder::insert_foreign(Token t, uint8_t ns) {
        if (ns == NsMath) {
            adjust_math_attrs(t.attrs);
        } else if (ns == NsSvg) {
            adjust_svg_attrs(t.attrs);
        }
        return insert_element(t, ns);
    }

    void TreeBuilder::insert_text(std::string_view data) {
        if (data.empty()) {
            return;
        }
        Place p = appropriate_place();
        if (n(p.parent).kind == KDocument) {
            return;
        }
        int prev = p.before >= 0 ? n(p.before).prev : n(p.parent).last;
        if (prev >= 0 && n(prev).kind == KText) {
            n(prev).data.append(data);
            return;
        }
        int t = new_node(KText);
        n(t).data = std::string(data);
        insert_before(p.parent, t, p.before);
    }

    void TreeBuilder::insert_comment(const Token& t, int parent) {
        int c = new_node(KComment);
        n(c).data = t.data;
        if (parent >= 0) {
            append(parent, c);
            return;
        }
        Place p = appropriate_place();
        insert_before(p.parent, c, p.before);
    }

    void TreeBuilder::insert_generic(const Token& t, uint8_t tok_state) {
        insert_element(t);
        _tok.state = tok_state;
        _original = _mode;
        _mode = MText;
    }

    uint64_t TreeBuilder::remake_cost(const std::vector<Attr>& attrs) noexcept {
        // the bytes an element made again holds: its arena node and its
        // managed node (HtmlBuilder: about 128 with its parent's slot and the
        // builder's entry), and each attribute twice (the arena's and the
        // managed copy, with their objects)
        uint64_t cost = sizeof(Node) + 128;
        for (const Attr& a : attrs) {
            cost += sizeof(Attr) + 16 + 2 * (a.name.size() + a.value.size());
        }
        return cost;
    }

    uint64_t TreeBuilder::attr_signature(const std::vector<Attr>& attrs) noexcept {
        sgcl::detail::KeyedHash h;
        uint64_t sig = attrs.size();
        for (const Attr& a : attrs) {
            sig += sgcl::detail::KeyedHash::combine(h(a.name), h(a.value));
        }
        return sig;
    }

    bool TreeBuilder::same_attributes(const std::vector<Attr>& x, const std::vector<Attr>& y) {
        if (x.size() != y.size()) {
            return false;
        }
        if (x.size() <= sgcl::detail::KeyIndex::Inline) {
            for (const Attr& a : x) {
                bool found = false;
                for (const Attr& b : y) {
                    if (a.name == b.name) {
                        found = a.value == b.value;
                        break;
                    }
                }
                if (!found) {
                    return false;
                }
            }
            return true;
        }
        sgcl::detail::KeyIndex index;   // y's names, views of y's strings, which stay put
        for (size_t k = 0; k < y.size(); ++k) {
            index.insert(y[k].name, k);
        }
        for (const Attr& a : x) {
            const size_t* at = index.find(a.name);
            if (!at || y[*at].value != a.value) {
                return false;
            }
        }
        return true;
    }

    void TreeBuilder::fmt_erase(size_t k) {
        if (_formatting[k].e >= 0) {
            --n(_formatting[k].e).listed;
        }
        _formatting.erase(_formatting.begin() + long(k));
    }

    void TreeBuilder::push_formatting(int e, const Token& t) {
        // Noah's Ark: at most three of the same name and attributes after
        // the last marker; and at most MaxFormatting entries after it, the
        // earliest dropped past them, so that a push compares with a
        // bounded part of the list (the standard has no such bound: a
        // hundred thousand distinct <b x…> were 5·10^9 comparisons)
        const uint64_t sig = attr_signature(t.attrs);
        int same = 0;
        size_t earliest = 0, first = _formatting.size(), after = 0;
        for (size_t k = _formatting.size(); k-- > 0;) {
            const Formatting& f = _formatting[k];
            if (f.e < 0) {
                break;
            }
            first = k;
            ++after;
            if (f.sig == sig && n(f.e).name == n(e).name && n(f.e).ns == n(e).ns
                && same_attributes(f.token.attrs, t.attrs)) {
                ++same;
                earliest = k;
            }
        }
        if (same >= 3) {
            fmt_erase(earliest);   // `first` still names the earliest after the marker
            --after;
        }
        if (after >= MaxFormatting) {
            fmt_erase(first);
        }
        _formatting.push_back(Formatting{e, t, sig, remake_cost(t.attrs)});
        ++n(e).listed;
    }

    void TreeBuilder::clear_to_marker() {
        while (!_formatting.empty()) {
            int f = _formatting.back().e;
            fmt_erase(_formatting.size() - 1);
            if (f < 0) {
                return;
            }
        }
    }

    int TreeBuilder::formatting_index(int e) noexcept {
        if (e < 0 || n(e).listed <= 0) {
            return -1;   // most nodes asked for (the adoption agency's) are in no list: no walk
        }
        for (size_t k = _formatting.size(); k-- > 0;) {
            if (_formatting[k].e == e) {
                return int(k);
            }
        }
        return -1;
    }

    void TreeBuilder::reconstruct_formatting() {
        if (_formatting.empty()) {
            return;
        }
        int last = _formatting.back().e;
        if (last < 0 || in_stack(last) || _remake.exhausted()) {
            return;
        }
        size_t k = _formatting.size() - 1;
        uint64_t cost = _formatting[k].cost;
        while (k > 0) {
            int prev = _formatting[k - 1].e;
            if (prev < 0 || in_stack(prev)) {
                break;
            }
            --k;
            cost += _formatting[k].cost;
        }
        // the elements made again, and the attributes they copy, out of a
        // budget proportional to the document: a list of thousands of
        // formatting elements made again for every paragraph after them
        // was quadratic in nodes. Past it the text goes on without them
        if (!_remake.spend(cost)) {
            return;
        }
        for (; k < _formatting.size(); ++k) {
            int e = insert_element(_formatting[k].token);
            fmt_set(k, e);
        }
    }

    bool TreeBuilder::adoption_agency(const std::string& subject) {
        int cur = current();
        if (is(cur, subject) && n(cur).listed == 0) {   // not in the list (no walk of it)
            _open.pop_back();
            return true;
        }
        for (int outer = 0; outer < 8; ++outer) {
            // the last formatting element of the subject's name after the last marker
            int fe = -1;
            int fe_index = -1;
            for (size_t k = _formatting.size(); k-- > 0;) {
                int f = _formatting[k].e;
                if (f < 0) {
                    break;
                }
                if (n(f).name == subject && n(f).ns == NsHtml) {
                    fe = f;
                    fe_index = int(k);
                    break;
                }
            }
            if (fe < 0) {
                return false;
            }
            if (!in_stack(fe)) {
                error("adoption-agency-1.2");
                fmt_erase(size_t(fe_index));
                return true;
            }
            if (!node_in_scope(fe)) {
                error("adoption-agency-4.4");
                return true;
            }
            if (fe != current()) {
                error("adoption-agency-1.3");
            }
            // no furthest block (no special element above fe, asked of the
            // stack's index): fe and what is above it popped, fe out of
            // the list — before the budgets, which would leave fe listed
            // and made again around the text after it
            const size_t fe_at = size_t(n(fe).at);
            if (_open.top_of(OpenStack::CatSpecial) <= int(fe_at)) {
                while (_open.size() > fe_at) {
                    _open.pop_back();
                }
                fmt_erase(size_t(fe_index));
                return true;
            }
            // the changes of the stack in its middle and the elements made
            // again, in all, out of budgets proportional to the document: a
            // formatting element moved up a hundred thousand nested blocks
            // one at a time, or one of 100 KB of attributes copied at each
            // step, was quadratic. Past them a loop under way ends as at
            // its count of 8, and a later one acts as any other end tag
            if (_open.shifted() > _shift_budget || _remake.exhausted()) {
                return outer > 0;
            }
            // the furthest block: the first special element above fe (the
            // ones passed are taken off by the inner loop below)
            int fb = -1;
            size_t fb_at = 0;
            for (size_t k = fe_at + 1; k < _open.size(); ++k) {
                if (_open.is(k, OpenStack::CatSpecial)) {
                    fb = _open[k];
                    fb_at = k;
                    break;
                }
            }
            int common = _open[fe_at - 1];
            int bookmark = formatting_index(fe);
            int last = fb;
            // the inner loop, from fb down to fe: one edit of the stack for
            // all its removals and replacements (none when fb stands on fe).
            // A removed entry is marked (j only goes down, so it is never
            // read again) and the marked ones are taken out once after the
            // loop: an erase in the middle of the vector for each moved
            // every entry above it, quadratic for <b>, n spans, n divs, </b>
            if (fb_at > fe_at + 1) {
                _open.edit_from(fe_at + 1, [&](std::vector<OpenStack::Entry>& above) {
                    size_t j = fb_at - (fe_at + 1);   // fb's index in `above`; fe stands below index 0
                    for (int inner = 1;; ++inner) {
                        if (j == 0) {
                            break;   // the next one down is fe
                        }
                        --j;
                        int node = above[j].node;
                        int fi = formatting_index(node);
                        if (inner > 3 && fi >= 0) {
                            fmt_erase(size_t(fi));
                            if (fi < bookmark) {
                                --bookmark;
                            }
                            fi = -1;
                        }
                        if (fi < 0) {
                            above[j].node = -1;   // taken off below, with the others
                            continue;
                        }
                        // a new element for the node's token, in the list and the stack
                        _remake.spend(_formatting[size_t(fi)].cost);
                        int e = create_element(_formatting[size_t(fi)].token, NsHtml);
                        fmt_set(size_t(fi), e);
                        above[j] = _open.make(e);
                        if (last == fb) {
                            bookmark = fi + 1;
                        }
                        detach(last);
                        append(e, last);
                        last = e;
                    }
                    std::erase_if(above, [](const OpenStack::Entry& x) { return x.node < 0; });
                });
            }
            // the last node into the common ancestor (or its foster place)
            detach(last);
            if (is_html(common) && one_of(n(common).name, {"table", "tbody", "tfoot", "thead", "tr"})) {
                bool saved = _foster;
                _foster = true;
                Place p = appropriate_place(common);
                _foster = saved;
                insert_before(p.parent, last, p.before);
            } else if (is(common, "template")) {
                append(n(common).content, last);
            } else {
                append(common, last);
            }
            // a new element for the formatting element, taking the furthest block's children
            int fi = formatting_index(fe);
            Token t = _formatting[size_t(fi)].token;
            uint64_t sig = _formatting[size_t(fi)].sig;
            uint64_t cost = _formatting[size_t(fi)].cost;
            _remake.spend(cost);
            int e = create_element(t, NsHtml);
            while (n(fb).first >= 0) {
                int c = n(fb).first;
                detach(c);
                append(e, c);
            }
            append(fb, e);
            fmt_erase(size_t(fi));
            if (fi < bookmark) {
                --bookmark;
            }
            if (bookmark > int(_formatting.size())) {
                bookmark = int(_formatting.size());
            }
            _formatting.insert(_formatting.begin() + bookmark, Formatting{e, std::move(t), sig, cost});
            ++n(e).listed;
            // fe off the stack and e just above fb: one edit
            const size_t fb_now = size_t(n(fb).at);
            OpenStack::Entry entry = _open.make(e);
            _open.edit_from(fe_at, [&](std::vector<OpenStack::Entry>& above) {
                above.insert(above.begin() + long(fb_now - fe_at + 1), entry);
                above.erase(above.begin());   // fe
            });
        }
        return true;
    }

    void TreeBuilder::reset_mode() noexcept {
        if (_open.empty()) {
            _mode = MInBody;
            return;
        }
        int j = _open.top_of(OpenStack::CatMode);
        mode_at(j > 0 ? size_t(j) : 0);
    }

    void TreeBuilder::mode_at(size_t k) noexcept {
        int node = _open[k];
        bool last = k == 0;
        if (last && _context >= 0) {
            node = _context;
        }
        if (!is_html(node)) {
            _mode = MInBody;
            return;
        }
        const std::string& name = n(node).name;
        if (name == "select") {
            if (!last) {
                // the walk down from it: a table before a template
                int table = _open.top("table"), templ = _open.top("template");
                if (table >= 0 && table > templ) {
                    _mode = MInSelectInTable;
                    return;
                }
            }
            _mode = MInSelect;
            return;
        }
        if ((name == "td" || name == "th") && !last) {
            _mode = MInCell;
            return;
        }
        if (name == "tr") {
            _mode = MInRow;
            return;
        }
        if (name == "tbody" || name == "thead" || name == "tfoot") {
            _mode = MInTableBody;
            return;
        }
        if (name == "caption") {
            _mode = MInCaption;
            return;
        }
        if (name == "colgroup") {
            _mode = MInColumnGroup;
            return;
        }
        if (name == "table") {
            _mode = MInTable;
            return;
        }
        if (name == "template") {
            _mode = _template_modes.empty() ? MInTemplate : _template_modes.back();
            return;
        }
        if (name == "head" && !last) {
            _mode = MInHead;
            return;
        }
        if (name == "body") {
            _mode = MInBody;
            return;
        }
        if (name == "frameset") {
            _mode = MInFrameset;
            return;
        }
        if (name == "html") {
            _mode = _head < 0 ? MBeforeHead : MAfterHead;
            return;
        }
        _mode = MInBody;
    }

    void TreeBuilder::run() {
        while (!_stopped) {
            _tok.cdata_allowed = !_open.empty() && !is_html(adjusted_current());
            _tok.next(_t);
            if (_t.type == TkCharacters) {
                std::string data = std::move(_t.data);
                size_t i = 0;
                if (_skip_lf) {
                    _skip_lf = false;
                    if (!data.empty() && data[0] == '\n') {
                        i = 1;
                    }
                }
                // segments of one class: white space, NUL, anything else
                while (i < data.size()) {
                    auto cls = [](char c) { return c == '\0' ? 1 : html_ws(c) ? 0 : 2; };
                    int k = cls(data[i]);
                    size_t j = i + 1;
                    if (k == 2) {
                        // text: to the next white space or NUL, sixteen bytes a step
                        const char* d = data.data();
                        j = size_t(sgcl::detail::text_simd::find_first_of(
                                       d + j, d + data.size(), sgcl::detail::text_simd::small_set('\0', '\t', '\n', '\f', '\r', ' ')) -
                                   d);
                    } else {
                        while (j < data.size() && cls(data[j]) == k) {
                            ++j;
                        }
                    }
                    _t.type = TkCharacters;
                    _t.data = data.substr(i, j - i);
                    dispatch();
                    i = j;
                }
                continue;
            }
            _skip_lf = false;
            dispatch();
            if (_t.type == TkEof) {
                // in template hands the end of file back for each
                // <template> still open: one more pass here, not one
                // more frame (DESIGN 545)
                while (_eof_again) {
                    _eof_again = false;
                    dispatch();
                }
                break;
            }
        }
    }

    bool TreeBuilder::html_ip(int i) noexcept {
        if (i < 0 || n(i).kind != KElement) {
            return false;
        }
        if (n(i).ns == NsSvg) {
            return one_of(n(i).name, {"foreignObject", "desc", "title"});
        }
        if (n(i).ns == NsMath && n(i).name == "annotation-xml") {
            // asked for every token while it is the current node: its
            // attributes read once, not for each token
            if (n(i).html_ip < 0) {
                n(i).html_ip = 0;
                for (const Attr& a : n(i).attrs) {
                    if (a.name == "encoding") {
                        std::string v;
                        for (char c : a.value) {
                            v.push_back(ascii_lower(c));
                        }
                        n(i).html_ip = v == "text/html" || v == "application/xhtml+xml";
                        break;
                    }
                }
            }
            return n(i).html_ip > 0;
        }
        return false;
    }

    void TreeBuilder::dispatch() {
        int acn = adjusted_current();
        bool html_rules = _open.empty() || is_html(acn)
            || (mathml_text_ip(acn) && _t.type == TkStartTag && _t.name != "mglyph" && _t.name != "malignmark")
            || (mathml_text_ip(acn) && _t.type == TkCharacters)
            || (acn >= 0 && n(acn).ns == NsMath && n(acn).name == "annotation-xml" && start("svg"))
            || (html_ip(acn) && (_t.type == TkStartTag || _t.type == TkCharacters))
            || _t.type == TkEof;
        if (html_rules) {
            process(_mode);
        } else {
            foreign();
        }
    }

    void TreeBuilder::process(uint8_t mode) {
        switch (mode) {
            case MInitial: initial(); break;
            case MBeforeHtml: before_html(); break;
            case MBeforeHead: before_head(); break;
            case MInHead: in_head(); break;
            case MInHeadNoscript: in_head_noscript(); break;
            case MAfterHead: after_head(); break;
            case MInBody: in_body(); break;
            case MText: text_mode(); break;
            case MInTable: in_table(); break;
            case MInTableText: in_table_text(); break;
            case MInCaption: in_caption(); break;
            case MInColumnGroup: in_column_group(); break;
            case MInTableBody: in_table_body(); break;
            case MInRow: in_row(); break;
            case MInCell: in_cell(); break;
            case MInSelect: in_select(); break;
            case MInSelectInTable: in_select_in_table(); break;
            case MInTemplate: in_template(); break;
            case MAfterBody: after_body(); break;
            case MInFrameset: in_frameset(); break;
            case MAfterFrameset: after_frameset(); break;
            case MAfterAfterBody: after_after_body(); break;
            case MAfterAfterFrameset: after_after_frameset(); break;
            default: break;
        }
    }

    bool TreeBuilder::starts_with_ci(std::string_view s, std::string_view p) noexcept {
        if (s.size() < p.size()) {
            return false;
        }
        for (size_t i = 0; i < p.size(); ++i) {
            if (ascii_lower(s[i]) != p[i]) {
                return false;
            }
        }
        return true;
    }

    void TreeBuilder::doctype_modes(const Token& t) {
        static constexpr std::string_view quirk_prefixes[] = {
            "+//silmaril//dtd html pro v0r11 19970101//", "-//as//dtd html 3.0 aswedit + extensions//",
            "-//advasoft ltd//dtd html 3.0 aswedit + extensions//", "-//ietf//dtd html 2.0 level 1//",
            "-//ietf//dtd html 2.0 level 2//", "-//ietf//dtd html 2.0 strict level 1//",
            "-//ietf//dtd html 2.0 strict level 2//", "-//ietf//dtd html 2.0 strict//", "-//ietf//dtd html 2.0//",
            "-//ietf//dtd html 2.1e//", "-//ietf//dtd html 3.0//", "-//ietf//dtd html 3.2 final//",
            "-//ietf//dtd html 3.2//", "-//ietf//dtd html 3//", "-//ietf//dtd html level 0//",
            "-//ietf//dtd html level 1//", "-//ietf//dtd html level 2//", "-//ietf//dtd html level 3//",
            "-//ietf//dtd html strict level 0//", "-//ietf//dtd html strict level 1//",
            "-//ietf//dtd html strict level 2//", "-//ietf//dtd html strict level 3//",
            "-//ietf//dtd html strict//", "-//ietf//dtd html//", "-//metrius//dtd metrius presentational//",
            "-//microsoft//dtd internet explorer 2.0 html strict//", "-//microsoft//dtd internet explorer 2.0 html//",
            "-//microsoft//dtd internet explorer 2.0 tables//", "-//microsoft//dtd internet explorer 3.0 html strict//",
            "-//microsoft//dtd internet explorer 3.0 html//", "-//microsoft//dtd internet explorer 3.0 tables//",
            "-//netscape comm. corp.//dtd html//", "-//netscape comm. corp.//dtd strict html//",
            "-//o'reilly and associates//dtd html 2.0//", "-//o'reilly and associates//dtd html extended 1.0//",
            "-//o'reilly and associates//dtd html extended relaxed 1.0//",
            "-//sq//dtd html 2.0 hotmetal + extensions//",
            "-//softquad software//dtd hotmetal pro 6.0::19990601::extensions to html 4.0//",
            "-//softquad//dtd hotmetal pro 4.0::19971010::extensions to html 4.0//",
            "-//spyglass//dtd html 2.0 extended//", "-//sun microsystems corp.//dtd hotjava html//",
            "-//sun microsystems corp.//dtd hotjava strict html//", "-//w3c//dtd html 3 1995-03-24//",
            "-//w3c//dtd html 3.2 draft//", "-//w3c//dtd html 3.2 final//", "-//w3c//dtd html 3.2//",
            "-//w3c//dtd html 3.2s draft//", "-//w3c//dtd html 4.0 frameset//", "-//w3c//dtd html 4.0 transitional//",
            "-//w3c//dtd html experimental 19960712//", "-//w3c//dtd html experimental 970421//",
            "-//w3c//dtd w3 html//", "-//w3o//dtd w3 html 3.0//", "-//webtechs//dtd mozilla html 2.0//",
            "-//webtechs//dtd mozilla html//",
        };
        const std::string& pub = t.public_id;
        const std::string& sys = t.system_id;
        bool quirks = t.force_quirks || !t.has_name || t.name != "html";
        if (!quirks && t.has_public) {
            if (equals_ci(pub, "-//w3o//dtd w3 html strict 3.0//en//") || equals_ci(pub, "-/w3c/dtd html 4.0 transitional/en")
                || equals_ci(pub, "html")) {
                quirks = true;
            }
            for (std::string_view p : quirk_prefixes) {
                if (starts_with_ci(pub, p)) {
                    quirks = true;
                    break;
                }
            }
            if (!t.has_system && (starts_with_ci(pub, "-//w3c//dtd html 4.01 frameset//")
                                  || starts_with_ci(pub, "-//w3c//dtd html 4.01 transitional//"))) {
                quirks = true;
            }
        }
        if (!quirks && t.has_system && equals_ci(sys, "http://www.ibm.com/data/dtd/v11/ibmxhtml1-transitional.dtd")) {
            quirks = true;
        }
        if (quirks) {
            _tree.quirks = true;
            return;
        }
        if (t.has_public && (starts_with_ci(pub, "-//w3c//dtd xhtml 1.0 frameset//")
                             || starts_with_ci(pub, "-//w3c//dtd xhtml 1.0 transitional//")
                             || (t.has_system && (starts_with_ci(pub, "-//w3c//dtd html 4.01 frameset//")
                                                  || starts_with_ci(pub, "-//w3c//dtd html 4.01 transitional//"))))) {
            _tree.limited_quirks = true;
        }
    }

    void TreeBuilder::initial() {
        if (_t.type == TkCharacters && ws_chars()) {
            return;
        }
        if (_t.type == TkComment) {
            insert_comment(_t, _tree.document);
            return;
        }
        if (_t.type == TkDoctype) {
            if (!_t.has_name || _t.name != "html" || _t.has_public
                || (_t.has_system && _t.system_id != "about:legacy-compat")) {
                error("bad-doctype");
            }
            int d = new_node(KDoctype);
            n(d).data = _t.has_name ? _t.name : std::string();
            _tree.doctype_public = _t.public_id;
            _tree.doctype_system = _t.system_id;
            append(_tree.document, d);
            doctype_modes(_t);
            _mode = MBeforeHtml;
            return;
        }
        error("missing-doctype");
        _tree.quirks = true;
        reprocess(MBeforeHtml);
    }

    void TreeBuilder::before_html() {
        if (_t.type == TkDoctype) {
            error("unexpected-doctype");
            return;
        }
        if (_t.type == TkComment) {
            insert_comment(_t, _tree.document);
            return;
        }
        if (_t.type == TkCharacters && ws_chars()) {
            return;
        }
        if (start("html")) {
            int e = create_element(_t, NsHtml);
            append(_tree.document, e);
            _open.push_back(e);
            _mode = MBeforeHead;
            return;
        }
        if (_t.type == TkEndTag && !one_of(_t.name, {"head", "body", "html", "br"})) {
            error("unexpected-end-tag");
            return;
        }
        Token html;
        html.type = TkStartTag;
        html.name = "html";
        int e = create_element(html, NsHtml);
        append(_tree.document, e);
        _open.push_back(e);
        reprocess(MBeforeHead);
    }

    void TreeBuilder::before_head() {
        if (_t.type == TkCharacters && ws_chars()) {
            return;
        }
        if (_t.type == TkComment) {
            insert_comment(_t);
            return;
        }
        if (_t.type == TkDoctype) {
            error("unexpected-doctype");
            return;
        }
        if (start("html")) {
            in_body();
            return;
        }
        if (start("head")) {
            _head = insert_element(_t);
            _mode = MInHead;
            return;
        }
        if (_t.type == TkEndTag && !one_of(_t.name, {"head", "body", "html", "br"})) {
            error("unexpected-end-tag");
            return;
        }
        Token head;
        head.type = TkStartTag;
        head.name = "head";
        _head = insert_element(head);
        reprocess(MInHead);
    }

    void TreeBuilder::in_head() {
        if (_t.type == TkCharacters && ws_chars()) {
            insert_text(_t.data);
            return;
        }
        if (_t.type == TkComment) {
            insert_comment(_t);
            return;
        }
        if (_t.type == TkDoctype) {
            error("unexpected-doctype");
            return;
        }
        if (start("html")) {
            // rules-lint: ok five insertion modes at most for a token (<table><caption><select><td>; the page of html_document): in_body takes a start tag html itself (merges its attributes), never back to in_head (TxtRecursionRows.HtmlTreeOnASmallStack)
            in_body();
            return;
        }
        if (start_of({"base", "basefont", "bgsound", "link"})) {
            insert_element(_t);
            _open.pop_back();
            return;
        }
        if (start("meta")) {
            insert_element(_t);
            _open.pop_back();
            return;
        }
        if (start("title")) {
            insert_generic(_t, SRcdata);
            return;
        }
        if ((start("noscript") && _scripting) || start_of({"noframes", "style"})) {
            insert_generic(_t, SRawtext);
            return;
        }
        if (start("noscript")) {
            insert_element(_t);
            _mode = MInHeadNoscript;
            return;
        }
        if (start("script")) {
            Place p = appropriate_place();
            int e = create_element(_t, NsHtml);
            insert_before(p.parent, e, p.before);
            _open.push_back(e);
            _tok.state = SScriptData;
            _original = _mode;
            _mode = MText;
            return;
        }
        if (end("head")) {
            _open.pop_back();
            _mode = MAfterHead;
            return;
        }
        if (start("template")) {
            insert_element(_t);
            push_marker();
            _frameset_ok = false;
            _mode = MInTemplate;
            _template_modes.push_back(MInTemplate);
            return;
        }
        if (end("template")) {
            if (!stack_has("template")) {
                error("unexpected-end-tag");
                return;
            }
            generate_implied_thoroughly();
            if (!is(current(), "template")) {
                error("unexpected-end-tag");
            }
            pop_until("template");
            clear_to_marker();
            if (!_template_modes.empty()) {
                _template_modes.pop_back();
            }
            reset_mode();
            return;
        }
        if (start("head") || (_t.type == TkEndTag && !one_of(_t.name, {"body", "html", "br"}))) {
            error("unexpected-token");
            return;
        }
        _open.pop_back();
        reprocess(MAfterHead);
    }

    void TreeBuilder::in_head_noscript() {
        if (_t.type == TkDoctype) {
            error("unexpected-doctype");
            return;
        }
        if (start("html")) {
            in_body();
            return;
        }
        if (end("noscript")) {
            _open.pop_back();
            _mode = MInHead;
            return;
        }
        if ((_t.type == TkCharacters && ws_chars()) || _t.type == TkComment
            || start_of({"basefont", "bgsound", "link", "meta", "noframes", "style"})) {
            in_head();
            return;
        }
        if (start_of({"head", "noscript"}) || (_t.type == TkEndTag && !end("br"))) {
            error("unexpected-token");
            return;
        }
        error("unexpected-token");
        _open.pop_back();
        reprocess(MInHead);
    }

    void TreeBuilder::after_head() {
        if (_t.type == TkCharacters && ws_chars()) {
            insert_text(_t.data);
            return;
        }
        if (_t.type == TkComment) {
            insert_comment(_t);
            return;
        }
        if (_t.type == TkDoctype) {
            error("unexpected-doctype");
            return;
        }
        if (start("html")) {
            in_body();
            return;
        }
        if (start("body")) {
            insert_element(_t);
            _frameset_ok = false;
            _mode = MInBody;
            return;
        }
        if (start("frameset")) {
            insert_element(_t);
            _mode = MInFrameset;
            return;
        }
        if (start_of({"base", "basefont", "bgsound", "link", "meta", "noframes", "script", "style", "template",
                      "title"})) {
            error("unexpected-start-tag");
            _open.push_back(_head);
            in_head();
            remove_from_stack(_head);
            return;
        }
        if (end("template")) {
            in_head();
            return;
        }
        if (start("head") || (_t.type == TkEndTag && !one_of(_t.name, {"body", "html", "br"}))) {
            error("unexpected-token");
            return;
        }
        Token body;
        body.type = TkStartTag;
        body.name = "body";
        insert_element(body);
        reprocess(MInBody);
    }

    void TreeBuilder::merge_attributes(int target) {
        std::vector<Attr>& have = n(target).attrs;
        have.reserve(have.size() + _t.attrs.size());   // the views below stay valid
        sgcl::detail::KeyIndex names;
        for (const Attr& a : have) {
            names.insert(a.name, 0);
        }
        for (const Attr& a : _t.attrs) {
            if (names.insert(a.name, 0).inserted) {
                have.push_back(a);
            }
        }
    }

    void TreeBuilder::any_other_end_tag() {
        int m = _open.top(_t.name);
        int s = _open.top_of(OpenStack::CatSpecial);
        if (m >= 0 && m >= s) {
            const size_t k = size_t(m);
            int node = _open[k];
            generate_implied(_t.name);
            if (node != current()) {
                error("unexpected-end-tag");
            }
            while (_open.size() > k) {
                _open.pop_back();
            }
            return;
        }
        if (s >= 0) {
            error("unexpected-end-tag");
        }
    }

    void TreeBuilder::in_body() {
        const Token& t = _t;
        if (t.type == TkCharacters) {
            if (nul_chars()) {
                error("unexpected-null-character");
                return;
            }
            reconstruct_formatting();
            insert_text(t.data);
            if (!ws_chars()) {
                _frameset_ok = false;
            }
            return;
        }
        if (t.type == TkComment) {
            insert_comment(t);
            return;
        }
        if (t.type == TkDoctype) {
            error("unexpected-doctype");
            return;
        }
        if (t.type == TkStartTag) {
            const std::string& name = t.name;
            if (name == "html") {
                error("unexpected-start-tag");
                if (stack_has("template")) {
                    return;
                }
                merge_attributes(_open[0]);
                return;
            }
            if (one_of(name, {"base", "basefont", "bgsound", "link", "meta", "noframes", "script", "style",
                              "template", "title"})) {
                // rules-lint: ok five insertion modes at most for a token (<table><caption><select><td>; the page of html_document): in_head takes these start tags itself; only a start tag html goes back to in_body, and this is none (TxtRecursionRows.HtmlTreeOnASmallStack)
                in_head();
                return;
            }
            if (name == "body") {
                error("unexpected-start-tag");
                if (_open.size() < 2 || !is(_open[1], "body") || stack_has("template")) {
                    return;
                }
                _frameset_ok = false;
                merge_attributes(_open[1]);
                return;
            }
            if (name == "frameset") {
                error("unexpected-start-tag");
                if (_open.size() < 2 || !is(_open[1], "body") || !_frameset_ok) {
                    return;
                }
                detach(_open[1]);
                while (_open.size() > 1) {
                    _open.pop_back();
                }
                insert_element(t);
                _mode = MInFrameset;
                return;
            }
            if (one_of(name, {"address", "article", "aside", "blockquote", "center", "details", "dialog", "dir",
                              "div", "dl", "fieldset", "figcaption", "figure", "footer", "header", "hgroup", "main",
                              "menu", "nav", "ol", "p", "search", "section", "summary", "ul"})) {
                if (in_scope("p", 2)) {
                    close_p();
                }
                insert_element(t);
                return;
            }
            if (one_of(name, {"h1", "h2", "h3", "h4", "h5", "h6"})) {
                if (in_scope("p", 2)) {
                    close_p();
                }
                if (is_html(current()) && one_of(n(current()).name, {"h1", "h2", "h3", "h4", "h5", "h6"})) {
                    error("unexpected-start-tag");
                    _open.pop_back();
                }
                insert_element(t);
                return;
            }
            if (name == "pre" || name == "listing") {
                if (in_scope("p", 2)) {
                    close_p();
                }
                insert_element(t);
                _skip_lf = true;
                _frameset_ok = false;
                return;
            }
            if (name == "form") {
                if (_form >= 0 && !stack_has("template")) {
                    error("unexpected-start-tag");
                    return;
                }
                if (in_scope("p", 2)) {
                    close_p();
                }
                int e = insert_element(t);
                if (!stack_has("template")) {
                    _form = e;
                }
                return;
            }
            if (name == "li" || name == "dd" || name == "dt") {
                _frameset_ok = false;
                // the walk from the top to an li (a dd or a dt), which a special
                // element but address, div and p stops
                int m = name == "li" ? _open.top("li") : std::max(_open.top("dd"), _open.top("dt"));
                if (m >= 0 && m >= _open.top_of(OpenStack::CatSpecialNotAdp)) {
                    int node = _open[size_t(m)];
                    generate_implied(n(node).name);
                    if (!is(current(), n(node).name)) {
                        error("unexpected-start-tag");
                    }
                    pop_until(n(node).name);
                }
                if (in_scope("p", 2)) {
                    close_p();
                }
                insert_element(t);
                return;
            }
            if (name == "plaintext") {
                if (in_scope("p", 2)) {
                    close_p();
                }
                insert_element(t);
                _tok.state = SPlaintext;
                return;
            }
            if (name == "button") {
                if (in_scope("button")) {
                    error("unexpected-start-tag");
                    generate_implied();
                    pop_until("button");
                }
                reconstruct_formatting();
                insert_element(t);
                _frameset_ok = false;
                return;
            }
            if (name == "a") {
                for (size_t k = _formatting.size(); k-- > 0;) {
                    int f = _formatting[k].e;
                    if (f < 0) {
                        break;
                    }
                    if (is(f, "a")) {
                        error("unexpected-start-tag");
                        std::string subject = "a";
                        Token saved = _t;
                        Token as_end;
                        as_end.type = TkEndTag;
                        as_end.name = "a";
                        _t = as_end;
                        if (!adoption_agency(subject)) {
                            any_other_end_tag();
                        }
                        _t = saved;
                        int fi = formatting_index(f);
                        if (fi >= 0) {
                            fmt_erase(size_t(fi));
                        }
                        remove_from_stack(f);
                        break;
                    }
                }
                reconstruct_formatting();
                int e = insert_element(_t);
                push_formatting(e, _t);
                return;
            }
            if (one_of(name, {"b", "big", "code", "em", "font", "i", "s", "small", "strike", "strong", "tt", "u"})) {
                reconstruct_formatting();
                int e = insert_element(t);
                push_formatting(e, t);
                return;
            }
            if (name == "nobr") {
                reconstruct_formatting();
                if (in_scope("nobr")) {
                    error("unexpected-start-tag");
                    Token saved = _t;
                    Token as_end;
                    as_end.type = TkEndTag;
                    as_end.name = "nobr";
                    _t = as_end;
                    if (!adoption_agency("nobr")) {
                        any_other_end_tag();
                    }
                    _t = saved;
                    reconstruct_formatting();
                }
                int e = insert_element(_t);
                push_formatting(e, _t);
                return;
            }
            if (one_of(name, {"applet", "marquee", "object"})) {
                reconstruct_formatting();
                insert_element(t);
                push_marker();
                _frameset_ok = false;
                return;
            }
            if (name == "table") {
                if (!_tree.quirks && in_scope("p", 2)) {
                    close_p();
                }
                insert_element(t);
                _frameset_ok = false;
                _mode = MInTable;
                return;
            }
            if (one_of(name, {"area", "br", "embed", "img", "keygen", "wbr"})) {
                reconstruct_formatting();
                insert_element(t);
                _open.pop_back();
                _frameset_ok = false;
                return;
            }
            if (name == "input") {
                reconstruct_formatting();
                insert_element(t);
                _open.pop_back();
                const Attr* type = t.attr("type");
                if (!type || !equals_ci(type->value, "hidden")) {
                    _frameset_ok = false;
                }
                return;
            }
            if (one_of(name, {"param", "source", "track"})) {
                insert_element(t);
                _open.pop_back();
                return;
            }
            if (name == "hr") {
                if (in_scope("p", 2)) {
                    close_p();
                }
                insert_element(t);
                _open.pop_back();
                _frameset_ok = false;
                return;
            }
            if (name == "image") {
                error("unexpected-start-tag");
                _t.name = "img";
                // rules-lint: ok five insertion modes at most for a token (the page of html_document): the token is img now, which in_body inserts with no call
                in_body();
                return;
            }
            if (name == "textarea") {
                insert_element(t);
                _skip_lf = true;
                _tok.state = SRcdata;
                _original = _mode;
                _frameset_ok = false;
                _mode = MText;
                return;
            }
            if (name == "xmp") {
                if (in_scope("p", 2)) {
                    close_p();
                }
                reconstruct_formatting();
                _frameset_ok = false;
                insert_generic(t, SRawtext);
                return;
            }
            if (name == "iframe") {
                _frameset_ok = false;
                insert_generic(t, SRawtext);
                return;
            }
            if (name == "noembed" || (name == "noscript" && _scripting)) {
                insert_generic(t, SRawtext);
                return;
            }
            if (name == "select") {
                reconstruct_formatting();
                insert_element(t);
                _frameset_ok = false;
                if (_mode == MInTable || _mode == MInCaption || _mode == MInTableBody || _mode == MInRow || _mode == MInCell) {
                    _mode = MInSelectInTable;
                } else {
                    _mode = MInSelect;
                }
                return;
            }
            if (name == "optgroup" || name == "option") {
                if (is(current(), "option")) {
                    _open.pop_back();
                }
                reconstruct_formatting();
                insert_element(t);
                return;
            }
            if (name == "rb" || name == "rtc") {
                if (in_scope("ruby")) {
                    generate_implied();
                    if (!is(current(), "ruby")) {
                        error("unexpected-start-tag");
                    }
                }
                insert_element(t);
                return;
            }
            if (name == "rp" || name == "rt") {
                if (in_scope("ruby")) {
                    generate_implied("rtc");
                    if (!is(current(), "rtc") && !is(current(), "ruby")) {
                        error("unexpected-start-tag");
                    }
                }
                insert_element(t);
                return;
            }
            if (name == "math" || name == "svg") {
                reconstruct_formatting();
                Token f = t;
                insert_foreign(f, name == "math" ? NsMath : NsSvg);
                if (t.self_closing) {
                    _open.pop_back();
                }
                return;
            }
            if (one_of(name, {"caption", "col", "colgroup", "frame", "head", "tbody", "td", "tfoot", "th", "thead",
                              "tr"})) {
                error("unexpected-start-tag");
                return;
            }
            reconstruct_formatting();
            insert_element(t);
            return;
        }
        if (t.type == TkEndTag) {
            const std::string& name = t.name;
            if (name == "template") {
                // rules-lint: ok five insertion modes at most for a token (<table><caption><select><td>; the page of html_document): in_head takes an end tag template itself, never back to in_body
                in_head();
                return;
            }
            if (name == "body" || name == "html") {
                if (!in_scope("body")) {
                    error("unexpected-end-tag");
                    return;
                }
                _mode = MAfterBody;
                if (name == "html") {
                    dispatch();
                }
                return;
            }
            if (one_of(name, {"address", "article", "aside", "blockquote", "button", "center", "details", "dialog",
                              "dir", "div", "dl", "fieldset", "figcaption", "figure", "footer", "header", "hgroup",
                              "listing", "main", "menu", "nav", "ol", "pre", "search", "section", "summary", "ul"})) {
                if (!in_scope(name)) {
                    error("unexpected-end-tag");
                    return;
                }
                generate_implied();
                if (!is(current(), name)) {
                    error("unexpected-end-tag");
                }
                pop_until(name);
                return;
            }
            if (name == "form") {
                if (!stack_has("template")) {
                    int node = _form;
                    _form = -1;
                    if (node < 0 || !node_in_scope(node)) {
                        error("unexpected-end-tag");
                        return;
                    }
                    generate_implied();
                    if (current() != node) {
                        error("unexpected-end-tag");
                    }
                    remove_from_stack(node);
                } else {
                    if (!in_scope("form")) {
                        error("unexpected-end-tag");
                        return;
                    }
                    generate_implied();
                    if (!is(current(), "form")) {
                        error("unexpected-end-tag");
                    }
                    pop_until("form");
                }
                return;
            }
            if (name == "p") {
                if (!in_scope("p", 2)) {
                    error("unexpected-end-tag");
                    Token p;
                    p.type = TkStartTag;
                    p.name = "p";
                    insert_element(p);
                }
                close_p();
                return;
            }
            if (name == "li") {
                if (!in_scope("li", 1)) {
                    error("unexpected-end-tag");
                    return;
                }
                generate_implied("li");
                if (!is(current(), "li")) {
                    error("unexpected-end-tag");
                }
                pop_until("li");
                return;
            }
            if (name == "dd" || name == "dt") {
                if (!in_scope(name)) {
                    error("unexpected-end-tag");
                    return;
                }
                generate_implied(name);
                if (!is(current(), name)) {
                    error("unexpected-end-tag");
                }
                pop_until(name);
                return;
            }
            if (one_of(name, {"h1", "h2", "h3", "h4", "h5", "h6"})) {
                if (!heading_in_scope()) {
                    error("unexpected-end-tag");
                    return;
                }
                generate_implied();
                if (!is(current(), name)) {
                    error("unexpected-end-tag");
                }
                pop_until_heading();
                return;
            }
            if (formatting(name)) {
                std::string subject = name;
                if (!adoption_agency(subject)) {
                    any_other_end_tag();
                }
                return;
            }
            if (one_of(name, {"applet", "marquee", "object"})) {
                if (!in_scope(name)) {
                    error("unexpected-end-tag");
                    return;
                }
                generate_implied();
                if (!is(current(), name)) {
                    error("unexpected-end-tag");
                }
                pop_until(name);
                clear_to_marker();
                return;
            }
            if (name == "br") {
                error("unexpected-end-tag");
                Token br;
                br.type = TkStartTag;
                br.name = "br";
                _t = br;
                // rules-lint: ok five insertion modes at most for a token (the page of html_document): the token is a start tag br now, which in_body inserts with no call
                in_body();
                return;
            }
            any_other_end_tag();
            return;
        }
        // end of file
        if (!_template_modes.empty()) {
            // rules-lint: ok five insertion modes at most for a token (<table><caption><select><td>; the page of html_document): in_template at the end of file goes back to no mode by a call (_eof_again: run() gives the token again)
            in_template();
            return;
        }
        _stopped = true;
    }

    void TreeBuilder::text_mode() {
        if (_t.type == TkCharacters) {
            insert_text(_t.data);
            return;
        }
        if (_t.type == TkEof) {
            error("eof-in-text");
            _open.pop_back();
            _mode = _original;
            dispatch();
            return;
        }
        if (_t.type == TkEndTag) {
            _open.pop_back();
            _mode = _original;
        }
    }

    void TreeBuilder::clear_to_table_context(std::initializer_list<std::string_view> names) {
        while (!_open.empty()) {
            int c = current();
            if (is_html(c) && (one_of(n(c).name, names) || n(c).name == "template" || n(c).name == "html")) {
                return;
            }
            _open.pop_back();
        }
    }

    void TreeBuilder::in_table() {
        const Token& t = _t;
        if (t.type == TkCharacters && is_html(current())
            && one_of(n(current()).name, {"table", "tbody", "template", "tfoot", "thead", "tr"})) {
            _pending.clear();
            _pending_nonws = false;
            _original = _mode;
            _mode = MInTableText;
            dispatch();
            return;
        }
        if (t.type == TkComment) {
            insert_comment(t);
            return;
        }
        if (t.type == TkDoctype) {
            error("unexpected-doctype");
            return;
        }
        if (t.type == TkStartTag) {
            const std::string& name = t.name;
            if (name == "caption") {
                clear_to_table_context({"table"});
                push_marker();
                insert_element(t);
                _mode = MInCaption;
                return;
            }
            if (name == "colgroup") {
                clear_to_table_context({"table"});
                insert_element(t);
                _mode = MInColumnGroup;
                return;
            }
            if (name == "col") {
                clear_to_table_context({"table"});
                Token cg;
                cg.type = TkStartTag;
                cg.name = "colgroup";
                insert_element(cg);
                reprocess(MInColumnGroup);
                return;
            }
            if (one_of(name, {"tbody", "tfoot", "thead"})) {
                clear_to_table_context({"table"});
                insert_element(t);
                _mode = MInTableBody;
                return;
            }
            if (one_of(name, {"td", "th", "tr"})) {
                clear_to_table_context({"table"});
                Token tb;
                tb.type = TkStartTag;
                tb.name = "tbody";
                insert_element(tb);
                reprocess(MInTableBody);
                return;
            }
            if (name == "table") {
                error("unexpected-start-tag");
                if (!in_scope("table", 3)) {
                    return;
                }
                pop_until("table");
                reset_mode();
                dispatch();
                return;
            }
            if (one_of(name, {"style", "script", "template"})) {
                in_head();
                return;
            }
            if (name == "input") {
                const Attr* type = t.attr("type");
                if (type && equals_ci(type->value, "hidden")) {
                    error("unexpected-start-tag");
                    insert_element(t);
                    _open.pop_back();
                    return;
                }
            }
            if (name == "form") {
                error("unexpected-start-tag");
                if (stack_has("template") || _form >= 0) {
                    return;
                }
                _form = insert_element(t);
                _open.pop_back();
                return;
            }
        }
        if (t.type == TkEndTag) {
            const std::string& name = t.name;
            if (name == "table") {
                if (!in_scope("table", 3)) {
                    error("unexpected-end-tag");
                    return;
                }
                pop_until("table");
                reset_mode();
                return;
            }
            if (one_of(name, {"body", "caption", "col", "colgroup", "html", "tbody", "td", "tfoot", "th", "thead",
                              "tr"})) {
                error("unexpected-end-tag");
                return;
            }
            if (name == "template") {
                in_head();
                return;
            }
        }
        if (t.type == TkEof) {
            in_body();
            return;
        }
        error("unexpected-token-in-table");
        _foster = true;
        in_body();
        _foster = false;
    }

    void TreeBuilder::in_table_text() {
        if (_t.type == TkCharacters) {
            if (nul_chars()) {
                error("unexpected-null-character");
                return;
            }
            _pending.append(_t.data);
            if (!ws_chars()) {
                _pending_nonws = true;
            }
            return;
        }
        if (_pending_nonws) {
            error("unexpected-character-in-table");
            Token saved = _t;
            _t.clear();
            _t.type = TkCharacters;
            _t.data = _pending;
            _foster = true;
            // as in body: formatting reconstructed, the text inserted, frameset-ok off
            reconstruct_formatting();
            insert_text(_pending);
            _frameset_ok = false;
            _foster = false;
            _t = saved;
        } else {
            insert_text(_pending);
        }
        _pending.clear();
        _pending_nonws = false;
        _mode = _original;
        dispatch();
    }

    void TreeBuilder::in_caption() {
        const Token& t = _t;
        bool table_start = start_of({"caption", "col", "colgroup", "tbody", "td", "tfoot", "th", "thead", "tr"});
        if (end("caption") || table_start || end("table")) {
            if (!in_scope("caption", 3)) {
                error("unexpected-token");
                return;
            }
            generate_implied();
            if (!is(current(), "caption")) {
                error("unexpected-token");
            }
            pop_until("caption");
            clear_to_marker();
            _mode = MInTable;
            if (!end("caption")) {
                dispatch();
            }
            return;
        }
        if (t.type == TkEndTag && one_of(t.name, {"body", "col", "colgroup", "html", "tbody", "td", "tfoot", "th",
                                                  "thead", "tr"})) {
            error("unexpected-end-tag");
            return;
        }
        in_body();
    }

    void TreeBuilder::in_column_group() {
        const Token& t = _t;
        if (t.type == TkCharacters && ws_chars()) {
            insert_text(t.data);
            return;
        }
        if (t.type == TkComment) {
            insert_comment(t);
            return;
        }
        if (t.type == TkDoctype) {
            error("unexpected-doctype");
            return;
        }
        if (start("html")) {
            in_body();
            return;
        }
        if (start("col")) {
            insert_element(t);
            _open.pop_back();
            return;
        }
        if (end("colgroup")) {
            if (!is(current(), "colgroup")) {
                error("unexpected-end-tag");
                return;
            }
            _open.pop_back();
            _mode = MInTable;
            return;
        }
        if (end("col")) {
            error("unexpected-end-tag");
            return;
        }
        if (start("template") || end("template")) {
            in_head();
            return;
        }
        if (t.type == TkEof) {
            in_body();
            return;
        }
        if (!is(current(), "colgroup")) {
            error("unexpected-token");
            return;
        }
        _open.pop_back();
        reprocess(MInTable);
    }

    void TreeBuilder::in_table_body() {
        const Token& t = _t;
        if (start("tr")) {
            clear_to_table_context({"tbody", "tfoot", "thead"});
            insert_element(t);
            _mode = MInRow;
            return;
        }
        if (start_of({"th", "td"})) {
            error("unexpected-start-tag");
            clear_to_table_context({"tbody", "tfoot", "thead"});
            Token tr;
            tr.type = TkStartTag;
            tr.name = "tr";
            insert_element(tr);
            reprocess(MInRow);
            return;
        }
        if (end_of({"tbody", "tfoot", "thead"})) {
            if (!in_scope(t.name, 3)) {
                error("unexpected-end-tag");
                return;
            }
            clear_to_table_context({"tbody", "tfoot", "thead"});
            _open.pop_back();
            _mode = MInTable;
            return;
        }
        if (start_of({"caption", "col", "colgroup", "tbody", "tfoot", "thead"}) || end("table")) {
            if (!in_scope("tbody", 3) && !in_scope("thead", 3) && !in_scope("tfoot", 3)) {
                error("unexpected-token");
                return;
            }
            clear_to_table_context({"tbody", "tfoot", "thead"});
            _open.pop_back();
            reprocess(MInTable);
            return;
        }
        if (end_of({"body", "caption", "col", "colgroup", "html", "td", "th", "tr"})) {
            error("unexpected-end-tag");
            return;
        }
        in_table();
    }

    void TreeBuilder::in_row() {
        const Token& t = _t;
        if (start_of({"th", "td"})) {
            clear_to_table_context({"tr"});
            insert_element(t);
            _mode = MInCell;
            push_marker();
            return;
        }
        if (end("tr")) {
            if (!in_scope("tr", 3)) {
                error("unexpected-end-tag");
                return;
            }
            clear_to_table_context({"tr"});
            _open.pop_back();
            _mode = MInTableBody;
            return;
        }
        if (start_of({"caption", "col", "colgroup", "tbody", "tfoot", "thead", "tr"}) || end("table")) {
            if (!in_scope("tr", 3)) {
                error("unexpected-token");
                return;
            }
            clear_to_table_context({"tr"});
            _open.pop_back();
            reprocess(MInTableBody);
            return;
        }
        if (end_of({"tbody", "tfoot", "thead"})) {
            if (!in_scope(t.name, 3)) {
                error("unexpected-end-tag");
                return;
            }
            if (!in_scope("tr", 3)) {
                return;
            }
            clear_to_table_context({"tr"});
            _open.pop_back();
            reprocess(MInTableBody);
            return;
        }
        if (end_of({"body", "caption", "col", "colgroup", "html", "td", "th"})) {
            error("unexpected-end-tag");
            return;
        }
        in_table();
    }

    void TreeBuilder::close_cell() {
        generate_implied();
        if (!is(current(), "td") && !is(current(), "th")) {
            error("unexpected-token");
        }
        while (!_open.empty()) {
            int c = current();
            _open.pop_back();
            if (is(c, "td") || is(c, "th")) {
                break;
            }
        }
        clear_to_marker();
        _mode = MInRow;
    }

    void TreeBuilder::in_cell() {
        const Token& t = _t;
        if (end_of({"td", "th"})) {
            if (!in_scope(t.name, 3)) {
                error("unexpected-end-tag");
                return;
            }
            generate_implied();
            if (!is(current(), t.name)) {
                error("unexpected-end-tag");
            }
            pop_until(t.name);
            clear_to_marker();
            _mode = MInRow;
            return;
        }
        if (start_of({"caption", "col", "colgroup", "tbody", "td", "tfoot", "th", "thead", "tr"})) {
            if (!in_scope("td", 3) && !in_scope("th", 3)) {
                error("unexpected-start-tag");
                return;
            }
            close_cell();
            dispatch();
            return;
        }
        if (end_of({"body", "caption", "col", "colgroup", "html"})) {
            error("unexpected-end-tag");
            return;
        }
        if (end_of({"table", "tbody", "tfoot", "thead", "tr"})) {
            if (!in_scope(t.name, 3)) {
                error("unexpected-end-tag");
                return;
            }
            close_cell();
            dispatch();
            return;
        }
        in_body();
    }

    void TreeBuilder::in_select() {
        const Token& t = _t;
        if (t.type == TkCharacters) {
            if (nul_chars()) {
                error("unexpected-null-character");
                return;
            }
            insert_text(t.data);
            return;
        }
        if (t.type == TkComment) {
            insert_comment(t);
            return;
        }
        if (t.type == TkDoctype) {
            error("unexpected-doctype");
            return;
        }
        if (start("html")) {
            in_body();
            return;
        }
        if (start("option")) {
            if (is(current(), "option")) {
                _open.pop_back();
            }
            insert_element(t);
            return;
        }
        if (start("optgroup")) {
            if (is(current(), "option")) {
                _open.pop_back();
            }
            if (is(current(), "optgroup")) {
                _open.pop_back();
            }
            insert_element(t);
            return;
        }
        if (start("hr")) {
            if (is(current(), "option")) {
                _open.pop_back();
            }
            if (is(current(), "optgroup")) {
                _open.pop_back();
            }
            insert_element(t);
            _open.pop_back();
            return;
        }
        if (end("optgroup")) {
            if (is(current(), "option") && _open.size() >= 2 && is(_open[_open.size() - 2], "optgroup")) {
                _open.pop_back();
            }
            if (is(current(), "optgroup")) {
                _open.pop_back();
            } else {
                error("unexpected-end-tag");
            }
            return;
        }
        if (end("option")) {
            if (is(current(), "option")) {
                _open.pop_back();
            } else {
                error("unexpected-end-tag");
            }
            return;
        }
        if (end("select")) {
            if (!in_scope("select", 4)) {
                error("unexpected-end-tag");
                return;
            }
            pop_until("select");
            reset_mode();
            return;
        }
        if (start("select")) {
            error("unexpected-start-tag");
            if (!in_scope("select", 4)) {
                return;
            }
            pop_until("select");
            reset_mode();
            return;
        }
        if (start_of({"input", "keygen", "textarea"})) {
            error("unexpected-start-tag");
            if (!in_scope("select", 4)) {
                return;
            }
            pop_until("select");
            reset_mode();
            dispatch();
            return;
        }
        if (start_of({"script", "template"}) || end("template")) {
            in_head();
            return;
        }
        if (t.type == TkEof) {
            in_body();
            return;
        }
        error("unexpected-token-in-select");
    }

    void TreeBuilder::in_select_in_table() {
        const Token& t = _t;
        if (start_of({"caption", "table", "tbody", "tfoot", "thead", "tr", "td", "th"})) {
            error("unexpected-start-tag");
            pop_until("select");
            reset_mode();
            dispatch();
            return;
        }
        if (end_of({"caption", "table", "tbody", "tfoot", "thead", "tr", "td", "th"})) {
            error("unexpected-end-tag");
            if (!in_scope(t.name, 3)) {
                return;
            }
            pop_until("select");
            reset_mode();
            dispatch();
            return;
        }
        in_select();
    }

    void TreeBuilder::in_template() {
        const Token& t = _t;
        if (t.type == TkCharacters || t.type == TkComment || t.type == TkDoctype) {
            // rules-lint: ok five insertion modes at most for a token (<table><caption><select><td>; the page of html_document): in_body sends only the end of file to in_template, and this is characters, a comment or a doctype
            in_body();
            return;
        }
        if (start_of({"base", "basefont", "bgsound", "link", "meta", "noframes", "script", "style", "template",
                      "title"})
            || end("template")) {
            in_head();
            return;
        }
        auto switch_to = [&](uint8_t mode) {
            if (!_template_modes.empty()) {
                _template_modes.pop_back();
            }
            _template_modes.push_back(mode);
            reprocess(mode);
        };
        if (start_of({"caption", "colgroup", "tbody", "tfoot", "thead"})) {
            switch_to(MInTable);
            return;
        }
        if (start("col")) {
            switch_to(MInColumnGroup);
            return;
        }
        if (start("tr")) {
            switch_to(MInTableBody);
            return;
        }
        if (start_of({"td", "th"})) {
            switch_to(MInRow);
            return;
        }
        if (t.type == TkStartTag) {
            switch_to(MInBody);
            return;
        }
        if (t.type == TkEndTag) {
            error("unexpected-end-tag");
            return;
        }
        // end of file
        if (!stack_has("template")) {
            _stopped = true;
            return;
        }
        error("eof-in-template");
        pop_until("template");
        clear_to_marker();
        if (!_template_modes.empty()) {
            _template_modes.pop_back();
        }
        reset_mode();
        // the token again in the mode reset: by run(), once every frame
        // that led here has returned (each of them ends with the call
        // that led here at the end of file), so that templates nested
        // to any depth do not nest calls
        _eof_again = true;
    }

    void TreeBuilder::after_body() {
        const Token& t = _t;
        if (t.type == TkCharacters && ws_chars()) {
            in_body();
            return;
        }
        if (t.type == TkComment) {
            insert_comment(t, _open[0]);
            return;
        }
        if (t.type == TkDoctype) {
            error("unexpected-doctype");
            return;
        }
        if (start("html")) {
            in_body();
            return;
        }
        if (end("html")) {
            if (_context >= 0) {
                error("unexpected-end-tag");
                return;
            }
            _mode = MAfterAfterBody;
            return;
        }
        if (t.type == TkEof) {
            _stopped = true;
            return;
        }
        error("unexpected-token-after-body");
        reprocess(MInBody);
    }

    void TreeBuilder::in_frameset() {
        const Token& t = _t;
        if (t.type == TkCharacters) {
            // only the white space of a run is kept
            if (ws_chars()) {
                insert_text(t.data);
            } else {
                error("unexpected-character");
            }
            return;
        }
        if (t.type == TkComment) {
            insert_comment(t);
            return;
        }
        if (t.type == TkDoctype) {
            error("unexpected-doctype");
            return;
        }
        if (start("html")) {
            in_body();
            return;
        }
        if (start("frameset")) {
            insert_element(t);
            return;
        }
        if (end("frameset")) {
            if (current() == _open[0]) {
                error("unexpected-end-tag");
                return;
            }
            _open.pop_back();
            if (_context < 0 && !is(current(), "frameset")) {
                _mode = MAfterFrameset;
            }
            return;
        }
        if (start("frame")) {
            insert_element(t);
            _open.pop_back();
            return;
        }
        if (start("noframes")) {
            in_head();
            return;
        }
        if (t.type == TkEof) {
            if (current() != _open[0]) {
                error("eof-in-frameset");
            }
            _stopped = true;
            return;
        }
        error("unexpected-token-in-frameset");
    }

    void TreeBuilder::after_frameset() {
        const Token& t = _t;
        if (t.type == TkCharacters) {
            if (ws_chars()) {
                insert_text(t.data);
            } else {
                error("unexpected-character");
            }
            return;
        }
        if (t.type == TkComment) {
            insert_comment(t);
            return;
        }
        if (t.type == TkDoctype) {
            error("unexpected-doctype");
            return;
        }
        if (start("html")) {
            in_body();
            return;
        }
        if (end("html")) {
            _mode = MAfterAfterFrameset;
            return;
        }
        if (start("noframes")) {
            in_head();
            return;
        }
        if (t.type == TkEof) {
            _stopped = true;
            return;
        }
        error("unexpected-token-after-frameset");
    }

    void TreeBuilder::after_after_body() {
        const Token& t = _t;
        if (t.type == TkComment) {
            insert_comment(t, _tree.document);
            return;
        }
        if (t.type == TkDoctype || (t.type == TkCharacters && ws_chars()) || start("html")) {
            in_body();
            return;
        }
        if (t.type == TkEof) {
            _stopped = true;
            return;
        }
        error("unexpected-token-after-body");
        reprocess(MInBody);
    }

    void TreeBuilder::after_after_frameset() {
        const Token& t = _t;
        if (t.type == TkComment) {
            insert_comment(t, _tree.document);
            return;
        }
        if (t.type == TkDoctype || (t.type == TkCharacters && ws_chars()) || start("html")) {
            in_body();
            return;
        }
        if (t.type == TkEof) {
            _stopped = true;
            return;
        }
        if (start("noframes")) {
            in_head();
            return;
        }
        error("unexpected-token-after-frameset");
    }

    void TreeBuilder::foreign() {
        Token& t = _t;
        if (t.type == TkCharacters) {
            if (nul_chars()) {
                error("unexpected-null-character");
                std::string r;
                for (size_t k = 0; k < t.data.size(); ++k) {
                    r.append("\xEF\xBF\xBD");
                }
                insert_text(r);
                return;
            }
            insert_text(t.data);
            if (!ws_chars()) {
                _frameset_ok = false;
            }
            return;
        }
        if (t.type == TkComment) {
            insert_comment(t);
            return;
        }
        if (t.type == TkDoctype) {
            error("unexpected-doctype");
            return;
        }
        bool breakout = t.type == TkStartTag
            && (one_of(t.name, {"b", "big", "blockquote", "body", "br", "center", "code", "dd", "div", "dl", "dt",
                                "em", "embed", "h1", "h2", "h3", "h4", "h5", "h6", "head", "hr", "i", "img", "li",
                                "listing", "menu", "meta", "nobr", "ol", "p", "pre", "ruby", "s", "small", "span",
                                "strong", "strike", "sub", "sup", "table", "tt", "u", "ul", "var"})
                || (t.name == "font" && (t.attr("color") || t.attr("face") || t.attr("size"))));
        if (breakout || end("br") || end("p")) {
            error("unexpected-html-element-in-foreign-content");
            while (!_open.empty()) {
                int c = current();
                if (is_html(c) || mathml_text_ip(c) || html_ip(c)) {
                    break;
                }
                _open.pop_back();
            }
            process(_mode);
            return;
        }
        if (t.type == TkStartTag) {
            int acn = adjusted_current();
            uint8_t ns = n(acn).ns;
            Token f = t;
            if (ns == NsSvg) {
                adjust_svg_name(f.name);
            }
            insert_foreign(f, ns);
            if (t.self_closing) {
                _open.pop_back();
            }
            return;
        }
        if (t.type == TkEndTag) {
            // the end tag of a foreign element of its name, case-insensitively
            if (t.name == "script" && is(current(), "script", NsSvg)) {
                _open.pop_back();
                return;
            }
            size_t k = _open.size() - 1;
            int node = _open[k];
            auto lower_eq = [&](int i) {
                const std::string& a = n(i).name;
                if (a.size() != t.name.size()) {
                    return false;
                }
                for (size_t j = 0; j < a.size(); ++j) {
                    if (ascii_lower(a[j]) != t.name[j]) {
                        return false;
                    }
                }
                return true;
            };
            if (!lower_eq(node)) {
                error("unexpected-end-tag");
            }
            if (k == 0) {
                return;
            }
            if (lower_eq(node)) {
                _open.pop_back();
                return;
            }
            // the walk down from the top: through the elements of other
            // namespaces to the first HTML one (which processes the token
            // by the insertion mode), the topmost of the name popped with
            // what stands above it; the bottom entry ends it
            int html = _open.below(k - 1, OpenStack::CatHtml);
            int m = _open.top_foreign(t.name);
            if (m > html && m >= 1) {
                while (_open.size() > size_t(m)) {
                    _open.pop_back();
                }
                return;
            }
            if (html >= 0) {
                process(_mode);
            }
        }
    }
}
