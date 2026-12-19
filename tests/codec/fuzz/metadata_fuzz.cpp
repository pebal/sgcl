//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The metadata reader (metadata.h) on any bytes: as a file of any format
// (the containers of JPEG, PNG, WebP, TIFF and HEIF walked, their EXIF and
// XMP read), and the same bytes as an EXIF block and an XMP packet. Every
// field is asked for, with a zone and without; what is read must be in its
// range (orientation 1..8, a place on the globe, a rating -1..5), and no
// read may pass the bytes (ASan), loop (the timeout) or throw. And the walk
// of XMP's rdf:Description elements, a loop over the elements open since
// package 1214, against the recursion it replaced (here without the cap of
// 64 levels that recursion had): the same values from a packet the first
// KB of the input builds, nested up to 500 levels (xml::parse takes 512);
// the packets past 64 levels, which the old walk did not read, are counted,
// printed at the end, and a run of 1000 packets or more reaching none fails.
#include <sgcl/codec/codec.h>
#include <sgcl/encoding/xml.h>
#include <src/codec/detail/metadata_reader.h>   // the library's: the XMP walk and its pieces (DESIGN 571)

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <string>
#include <vector>

namespace {
    using namespace sgcl;

    void ask(const codec::metadata& m) {
        (void)m.make();
        (void)m.model();
        (void)m.lens_make();
        (void)m.lens_model();
        (void)m.software();
        (void)m.artist();
        (void)m.copyright();
        (void)m.description();
        (void)m.date_time_original();
        (void)m.date_time_digitized(time::zone::fixed(std::chrono::minutes(-330)));
        (void)m.date_time();
        (void)m.gps_time();
        (void)m.exposure_time();
        (void)m.f_number();
        (void)m.iso();
        (void)m.exposure_bias();
        (void)m.focal_length();
        (void)m.focal_length_35mm();
        (void)m.flash_fired();
        (void)m.width();
        (void)m.height();
        if (m.orientation() < 1 || m.orientation() > 8) {
            std::abort();
        }
        if (auto r = m.rating(); r && (*r < -1 || *r > 5)) {
            std::abort();
        }
        if (auto l = m.location(); l && !(std::fabs(l->latitude) <= 90 && std::fabs(l->longitude) <= 180)) {
            std::abort();
        }
        (void)m.exif();
        (void)m.xmp();
    }

    namespace md = sgcl::codec::detail;

    // The walk before package 1214, a call a level, without its cap: the
    // reference of the loop's order and values
    void reference_walk(const encoding::xml& e, md::XmpValues& out) {
        const bool description = md::meta_view(e.namespace_uri()) == md::XmpRdf && md::meta_view(e.local_name()) == "Description";
        if (description) {
            for (const auto& a : e.attributes()) {
                out.put(md::xmp_field(md::meta_view(a.namespace_uri), md::meta_local(md::meta_view(a.name))), md::meta_view(a.value));
            }
        }
        for (const encoding::xml& c : e.children()) {
            if (!c.is_element()) {
                continue;
            }
            if (description) {
                const md::XmpField f = md::xmp_field(md::meta_view(c.namespace_uri()), md::meta_view(c.local_name()));
                if (f == md::XmpField::flash) {
                    md::xmp_fired(c, out);
                    continue;
                }
                if (f != md::XmpField::none) {
                    if (auto v = md::xmp_value(c)) {
                        out.put(f, md::meta_view(*v));
                    }
                    continue;
                }
            }
            reference_walk(c, out);
        }
    }

    bool same(const md::XmpValues& a, const md::XmpValues& b) {
        for (size_t i = 0; i < std::size(a.v); ++i) {
            if (a.have[i] != b.have[i] || (a.have[i] && a.v[i] != b.v[i])) {
                return false;
            }
        }
        return a.fired == b.fired;
    }

    // How many packets reached the deep path, nested past 64 levels (where
    // the old walk stopped): printed at the end, and a run of 1000 packets
    // or more reaching none fails
    struct Packets {
        size_t made = 0, past64 = 0;
    };
    Packets packets;
    constexpr size_t ReachPackets = 1000;

    void report_reach() {
        std::fprintf(stderr, "metadata_fuzz: %zu XMP packets walked, %zu nested past 64 levels\n", packets.made, packets.past64);
        if (packets.made >= ReachPackets && packets.past64 == 0) {
            __builtin_trap();
        }
    }

    // A packet of the bytes, one an element: a Description (with tiff:Make,
    // tiff:Model or no attribute), an end, a property element (Make, Model,
    // Artist), an rdf:Bag with an attribute it does not take, an exif:Flash
    // with its Fired, a text; each value names its byte, so that the first
    // of a property kept tells the order. `depth` is the deepest level
    std::string packet_of(const uint8_t* data, size_t size, size_t& depth) {
        std::string x = R"(<x:xmpmeta xmlns:x="adobe:ns:meta/"><rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#" )"
                        R"(xmlns:tiff="http://ns.adobe.com/tiff/1.0/" xmlns:exif="http://ns.adobe.com/exif/1.0/">)";
        std::vector<bool> open;   // true: an rdf:Description, false: an rdf:Bag
        depth = 0;
        for (size_t i = 0; i < size; ++i) {
            const uint8_t b = data[i];
            const std::string v = std::to_string(i);
            switch (b % 8) {
                case 0: case 1: case 2:
                    if (open.size() < 500) {
                        x += "<rdf:Description";
                        x += b / 8 % 3 == 0 ? " tiff:Make=\"m" + v + "\"" : b / 8 % 3 == 1 ? " tiff:Model=\"o" + v + "\"" : std::string();
                        x += ">";
                        open.push_back(true);
                    }
                    break;
                case 3:
                    if (!open.empty()) {
                        x += open.back() ? "</rdf:Description>" : "</rdf:Bag>";
                        open.pop_back();
                    }
                    break;
                case 4:
                    x += b / 8 % 3 == 0 ? "<tiff:Make>e" + v + "</tiff:Make>" : b / 8 % 3 == 1 ? "<tiff:Model>e" + v + "</tiff:Model>"
                                                                                               : "<tiff:Artist>a" + v + "</tiff:Artist>";
                    break;
                case 5:
                    if (open.size() < 500) {
                        x += "<rdf:Bag tiff:Make=\"b" + v + "\">";
                        open.push_back(false);
                    }
                    break;
                case 6:
                    x += b / 8 % 2 ? "<exif:Flash exif:Fired=\"True\"/>" : "<exif:Flash><rdf:Description exif:Fired=\"False\"/></exif:Flash>";
                    break;
                default:
                    x += "t" + v;
                    break;
            }
            depth = std::max(depth, open.size());
        }
        while (!open.empty()) {
            x += open.back() ? "</rdf:Description>" : "</rdf:Bag>";
            open.pop_back();
        }
        return x + "</rdf:RDF></x:xmpmeta>";
    }

    void walks(const uint8_t* data, size_t size) {
        static const bool reported = std::atexit(report_reach) == 0;
        (void)reported;
        size_t depth = 0;
        const std::string x = packet_of(data, std::min<size_t>(size, 1024), depth);
        auto tree = encoding::xml::parse(string(x.c_str()));
        if (!tree) {
            std::abort();   // the packet is well formed, 502 levels at most
        }
        md::XmpValues a, b;
        md::xmp_walk(*tree, a);
        reference_walk(*tree, b);
        if (!same(a, b)) {
            std::abort();
        }
        ++packets.made;
        packets.past64 += depth > 64;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    const span<const byte> bytes(reinterpret_cast<const byte*>(data), size);
    if (auto m = codec::metadata::read(bytes, {.max_pixels = 1 << 20, .max_metadata = 1 << 20})) {
        ask(*m);
    }
    const size_t half = size / 2;
    ask(codec::metadata::from_exif(span<const byte>(bytes.data(), half),
                                   string(reinterpret_cast<const char*>(data) + half, size - half)));
    walks(data, size);
    return 0;
}
