//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// stacktrace (sgcl/core/stacktrace.h): the walk of the frames, and what an
// address is. The walk: the frame records on arm64 (x29 and the return
// address above it, which every arm64 ABI keeps), _Unwind_Backtrace
// elsewhere, CaptureStackBackTrace on Windows. The names: the image's own
// symbol table (local functions included), the system's dladdr where it has
// none, demangled by the C++ runtime (__cxa_demangle). The file and line:
// the image's DWARF (dwarf.h, object_file.h), found
//   - on macOS: the image's own __DWARF segment, else a dSYM beside it of
//     the same LC_UUID (<image>.dSYM/Contents/Resources/DWARF/<name>), else
//     the debug map: the N_OSO object (a .o, or a member of a static
//     library "lib.a(member.o)") of the N_FUN function holding the
//     address, read with its relocations, the address moved into it by the
//     function's symbol;
//   - on ELF systems: the image's .debug_* sections (compressed ones
//     through compress's zlib or zstd, which compress installs when a
//     program links it: object_file.h, set_section_decompress), else the
//     separate debug file of its build id
//     (/usr/lib/debug/.build-id/xx/rest.debug) or of its .gnu_debuglink
//     (beside it, in .debug/ beside it, under /usr/lib/debug);
//   - on Windows: DbgHelp's SymGetLineFromAddr64 (the PDB).
// Per image an index is built on first use (the units' ranges, then a line
// program's table when an address falls in a unit of it, one per program)
// and kept: at most 64 MB in all, indexes and decompressed sections
// together, and 4096 images; room is made (the least recently used images
// dropped) before an image is read or a table made, and what would still
// not fit is not kept.
#include <sgcl/core/stacktrace.h>
#include <sgcl/core/detail/os.h>

#include <sgcl/core/aliases.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <src/core/stacktrace/dwarf.h>
#include <src/core/stacktrace/index.h>
#include <src/core/stacktrace/object_file.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#include <dbghelp.h>
#else
#include <cxxabi.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#if !defined(__APPLE__)
#include <link.h>
#endif
#if !(defined(__aarch64__) || defined(__arm64__))
#include <unwind.h>
#endif
#endif

namespace sgcl::inline v1 {
    struct stacktrace::State {
        std::vector<uintptr_t> frames;   // plain: the frames' addresses, at most MaxDepth (1024) (DESIGN 886)
    };

    namespace {
        constexpr size_t MaxDepth = 1024;
        using detail::stacktrace_index::MaxIndexBytes;
        constexpr size_t MaxImages = 4096;
        constexpr uint64_t BudgetPerByte = 16;

        // ---------------------------------------------------------------
        // The walk
        // ---------------------------------------------------------------
#if defined(_WIN32)
        SGCL_NOINLINE size_t walk(uintptr_t* out, size_t skip, size_t max) noexcept {
            void* frames[MaxDepth];
            const USHORT n = ::CaptureStackBackTrace(DWORD(skip + 1), DWORD(max), frames, nullptr);
            for (USHORT i = 0; i < n; ++i) {
                out[i] = uintptr_t(frames[i]);
            }
            return n;
        }
#elif defined(__aarch64__) || defined(__arm64__)
        // The frame records: x29 holds the record's address, [x29] the
        // caller's record, [x29 + 8] the return address; each record lies
        // above the one before it, inside the thread's stack
        SGCL_NOINLINE size_t walk(uintptr_t* out, size_t skip, size_t max) noexcept {
            uintptr_t lo = 0;
            uintptr_t hi = 0;
            if (!detail::os::thread_stack(lo, hi)) {
                return 0;
            }
            auto fp = reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
            ++skip;   // walk's own record: its return address is in current()
            size_t n = 0;
            while (n < max && fp >= lo && fp + 16 <= hi && (fp & 7) == 0) {
                const auto* record = reinterpret_cast<const uintptr_t*>(fp);
                const uintptr_t next = record[0];
                const uintptr_t ret = record[1] & 0x0000ffffffffffffull;   // a pointer's authentication or tag bits stripped
                if (ret == 0) {
                    break;
                }
                if (skip) {
                    --skip;
                } else {
                    out[n++] = ret;
                }
                if (next <= fp) {   // records go up the stack: anything else ends the walk
                    break;
                }
                fp = next;
            }
            return n;
        }
#else
        struct UnwindState {
            uintptr_t* out;
            size_t skip;
            size_t max;
            size_t n;
        };

        _Unwind_Reason_Code unwind_one(_Unwind_Context* context, void* arg) {
            auto* s = static_cast<UnwindState*>(arg);
            const auto ip = uintptr_t(_Unwind_GetIP(context));
            if (ip == 0) {
                return _URC_END_OF_STACK;
            }
            if (s->skip) {
                --s->skip;
                return _URC_NO_REASON;
            }
            s->out[s->n++] = ip;
            return s->n == s->max ? _URC_END_OF_STACK : _URC_NO_REASON;
        }

        SGCL_NOINLINE size_t walk(uintptr_t* out, size_t skip, size_t max) noexcept {
            UnwindState s{out, skip + 1, max, 0};   // walk's own frame left out
            if (max) {
                _Unwind_Backtrace(&unwind_one, &s);
            }
            return s.n;
        }
#endif

        // ---------------------------------------------------------------
        // The images' indexes
        // ---------------------------------------------------------------
        struct Mapping {
            const uint8_t* data = nullptr;
            size_t size = 0;

            Mapping() = default;
            Mapping(const Mapping&) = delete;
            Mapping& operator=(const Mapping&) = delete;

            ~Mapping() {
#if !defined(_WIN32)
                if (data) {
                    ::munmap(const_cast<uint8_t*>(data), size);
                }
#endif
            }
        };

        // The whole file, mapped read-only; empty when it cannot be
        std::unique_ptr<Mapping> map_file(const std::string& path) {
            auto m = std::make_unique<Mapping>();
#if !defined(_WIN32)
            const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
            if (fd < 0) {
                return m;
            }
            struct stat st;
            if (::fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
                void* p = ::mmap(nullptr, size_t(st.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
                if (p != MAP_FAILED) {
                    m->data = static_cast<const uint8_t*>(p);
                    m->size = size_t(st.st_size);
                }
            }
            ::close(fd);
#else
            (void)path;
#endif
            return m;
        }

        // One file's DWARF, read: its units and ranges, its line tables made
        // when first needed, one per line program, all of it held to `limit`
        // bytes (the cache's room, given before each question): what would
        // pass it is not made
        struct Debug {
            std::unique_ptr<Mapping> mapping;
            detail::object::File file;
            detail::dwarf::Sections sections;
            std::vector<detail::dwarf::Relocation> relocations;
            std::vector<detail::object::OwnedSection> owned;
            std::vector<detail::dwarf::Unit> units;
            std::vector<detail::dwarf::Range> ranges;
            std::vector<uint32_t> rangeless;   // the units with a line program and no range: asked when no range holds an address
            std::vector<uint64_t> programs;    // the line programs' offsets the units name, sorted, each once (never hashed: they are the file's)
            std::vector<std::unique_ptr<detail::dwarf::LineTable>> tables;   // one per program, in that order; null: not made
            detail::dwarf::Budget line_budget;   // the work of all the line tables together: 16 a byte of .debug_line (programs may overlap)
            bool has_dwarf = false;
            bool over = false;                 // a table was refused for want of room
            size_t bytes = 0;                  // what the index holds
            size_t limit = MaxIndexBytes;      // what it may hold

            bool open(const std::string& path, const detail::object::Bytes* slice = nullptr) {
                if (!slice) {
                    mapping = map_file(path);
                    if (!mapping->data) {
                        return false;
                    }
                    return open_bytes({mapping->data, mapping->size});
                }
                return open_bytes(*slice);
            }

            // The file read and its units indexed, within `limit`: an index
            // that would pass it is dropped (no lines for the file)
            bool open_bytes(detail::object::Bytes bytes_of_file) {
                file = detail::object::read_file(bytes_of_file, detail::object::host_cpu());
                if (file.kind == detail::object::Kind::none) {
                    return false;
                }
                bytes = file.symbols.capacity() * sizeof(detail::object::Symbol) + file.sections.capacity() * sizeof(detail::object::SectionInfo)
                      + file.map.functions.capacity() * sizeof(detail::object::MapFunction) + file.map.objects.capacity() * sizeof(std::string_view);
                has_dwarf = bytes < limit && detail::object::dwarf_sections(file, sections, relocations, owned, detail::object::library_inflate(), limit - bytes);
                for (const auto& o : owned) {
                    bytes += o.size;
                }
                bytes += relocations.capacity() * sizeof(detail::dwarf::Relocation);
                if (has_dwarf && bytes < limit) {
                    line_budget = {BudgetPerByte * sections.line.size + 4096};
                    detail::dwarf::Budget budget{BudgetPerByte * (sections.info.size + sections.rnglists.size + sections.ranges.size) + 4096};
                    detail::dwarf::read_units(sections, units, ranges, budget);
                    std::vector<bool> ranged(units.size());
                    for (const auto& x : ranges) {
                        ranged[x.unit] = true;
                    }
                    for (size_t u = 0; u < units.size(); ++u) {
                        if (!ranged[u] && units[u].has_line) {
                            rangeless.push_back(uint32_t(u));
                        }
                        if (units[u].has_line) {
                            programs.push_back(units[u].line_offset);
                        }
                    }
                    std::sort(programs.begin(), programs.end());
                    programs.erase(std::unique(programs.begin(), programs.end()), programs.end());
                    programs.shrink_to_fit();
                    tables.resize(programs.size());
                }
                bytes += units.capacity() * sizeof(detail::dwarf::Unit) + ranges.capacity() * sizeof(detail::dwarf::Range)
                       + rangeless.capacity() * sizeof(uint32_t) + programs.capacity() * sizeof(uint64_t)
                       + tables.capacity() * sizeof(std::unique_ptr<detail::dwarf::LineTable>);
                if (bytes > limit) {   // past the room: no index kept
                    drop();
                }
                return true;
            }

            void drop() {
                has_dwarf = false;
                sections = detail::dwarf::Sections();
                std::vector<detail::dwarf::Relocation>().swap(relocations);
                std::vector<detail::object::OwnedSection>().swap(owned);
                std::vector<detail::dwarf::Unit>().swap(units);
                std::vector<detail::dwarf::Range>().swap(ranges);
                std::vector<uint32_t>().swap(rangeless);
                std::vector<uint64_t>().swap(programs);
                std::vector<std::unique_ptr<detail::dwarf::LineTable>>().swap(tables);
                bytes = file.symbols.capacity() * sizeof(detail::object::Symbol) + file.sections.capacity() * sizeof(detail::object::SectionInfo)
                      + file.map.functions.capacity() * sizeof(detail::object::MapFunction) + file.map.objects.capacity() * sizeof(std::string_view);
            }

            // The line table of a unit's program: made once per program,
            // within the room left
            const detail::dwarf::LineTable* table(size_t unit) {
                if (unit >= units.size() || !units[unit].has_line) {
                    return nullptr;
                }
                const uint64_t at = units[unit].line_offset;
                const size_t k = size_t(std::lower_bound(programs.begin(), programs.end(), at) - programs.begin());   // every unit's program is there
                if (tables[k]) {
                    return tables[k].get();
                }
                if (bytes + sizeof(detail::dwarf::LineTable) >= limit) {
                    over = true;
                    return nullptr;
                }
                auto t = std::make_unique<detail::dwarf::LineTable>();
                const size_t room = limit - bytes - sizeof(detail::dwarf::LineTable);
                const bool ok = detail::dwarf::read_line_table(sections, at, &units[unit], *t, line_budget, room);
                const size_t held = t->rows.capacity() * sizeof(detail::dwarf::LineRow) + t->files.capacity() * sizeof(detail::dwarf::LineFile)
                                  + t->directories.capacity() * sizeof(std::string_view) + t->sequences.capacity() * sizeof(detail::dwarf::Sequence);
                if (!ok && t->over) {   // refused for want of room, not malformed: not kept
                    over = true;
                    return nullptr;
                }
                bytes += sizeof(detail::dwarf::LineTable) + held;
                tables[k] = std::move(t);
                return tables[k].get();
            }

            // The file and line of an address of this file's own space
            bool locate(uint64_t address, std::string& path, uint32_t& line) {
                auto r = std::upper_bound(ranges.begin(), ranges.end(), address, [](uint64_t a, const detail::dwarf::Range& x) { return a < x.low; });
                if (r != ranges.begin() && address < (r - 1)->high) {
                    return locate_in(size_t((r - 1)->unit), address, path, line);
                }
                for (uint32_t u : rangeless) {   // a unit with no ranges named: its table asked directly
                    if (locate_in(u, address, path, line)) {
                        return true;
                    }
                }
                return false;
            }

            bool locate_in(size_t unit, uint64_t address, std::string& path, uint32_t& line) {
                const detail::dwarf::LineTable* t = table(unit);
                if (!t) {
                    return false;
                }
                const detail::dwarf::LineRow* row = detail::dwarf::find_row(*t, address);
                if (!row) {
                    return false;
                }
                path = detail::dwarf::file_path(*t, row->file, units[unit].comp_dir);
                line = row->line;
                return true;
            }

            // The nearest function symbol at or below an address of the
            // file's space (a Mach-O's defined section symbols; an ELF's
            // functions), its name as the table has it
            std::string_view symbol_at(uint64_t address) const {
                std::string_view best;
                uint64_t best_value = 0;
                for (const auto& s : file.symbols) {
                    const bool defined = file.kind == detail::object::Kind::macho ? (s.type & 0xe0) == 0 && (s.type & 0x0e) == 0x0e
                                                                                   : (s.type & 0x0f) == 2 && s.section != 0;   // STT_FUNC, defined
                    if (defined && s.value <= address && s.value >= best_value && !s.name.empty()) {
                        best = s.name;
                        best_value = s.value;
                    }
                }
                return best;
            }
        };

        // An image of the process: its file, its DWARF (its own or a
        // dSYM's or a debug file's), and the object files of its debug map
        struct Image {
            std::string path;
            uintptr_t base = 0;     // where it is loaded (Mach-O: its header; ELF: its bias)
            uint64_t slide = 0;     // the run-time address less the file's
            std::unique_ptr<Debug> own;
            Debug* dwarf = nullptr;   // own, or the dSYM's / debug file's
            std::unique_ptr<Debug> separate;
            std::vector<std::pair<std::string, std::unique_ptr<Debug>>> objects;   // the debug map's, opened on demand
            std::vector<std::unique_ptr<Mapping>> archives;
            uint64_t last_use = 0;

            size_t bytes() const {
                size_t n = own ? own->bytes : 0;
                n += separate ? separate->bytes : 0;
                for (const auto& o : objects) {
                    n += o.second ? o.second->bytes : 0;
                }
                return n;
            }
        };

        std::string directory_of(const std::string& path) {
            const auto slash = path.rfind('/');
            return slash == std::string::npos ? std::string(".") : path.substr(0, slash);
        }

        std::string name_of(const std::string& path) {
            const auto slash = path.rfind('/');
            return slash == std::string::npos ? path : path.substr(slash + 1);
        }

        // A member of a static library ("lib.a(member.o)"): its bytes in the
        // archive (the common ar format, BSD's long names "#1/len" too)
        bool archive_member(const Mapping& m, const std::string& member, detail::object::Bytes& out) {
            if (m.size < 8 || std::memcmp(m.data, "!<arch>\n", 8) != 0) {
                return false;
            }
            size_t at = 8;
            while (m.size - at >= 60) {
                const char* h = reinterpret_cast<const char*>(m.data + at);
                std::string_view name(h, 16);
                const uint64_t size = std::strtoull(std::string(h + 48, 10).c_str(), nullptr, 10);
                size_t data = at + 60;
                if (size > m.size - data) {
                    return false;
                }
                uint64_t body = size;
                std::string_view real = name;
                if (name.substr(0, 3) == "#1/") {
                    const uint64_t n = std::strtoull(std::string(name.substr(3)).c_str(), nullptr, 10);
                    if (n > body) {
                        return false;
                    }
                    real = std::string_view(reinterpret_cast<const char*>(m.data + data), size_t(n));
                    real = real.substr(0, real.find('\0'));
                    data += size_t(n);
                    body -= n;
                } else {
                    real = real.substr(0, real.find_first_of("/ "));
                }
                if (real == member) {
                    out = {m.data + data, size_t(body)};
                    return true;
                }
                at = data + size_t(body) + ((data + size_t(body)) & 1);
                if (at < data) {
                    return false;
                }
            }
            return false;
        }

        // The cache of images, under its mutex
        struct Cache {
            std::mutex mutex;
            std::vector<std::unique_ptr<Image>> images;
            uint64_t clock = 0;

            size_t total() const {
                size_t t = 0;
                for (const auto& i : images) {
                    t += i->bytes();
                }
                return t;
            }

            // What the cache may still take
            size_t free_room() const {
                const size_t t = total();
                return t < MaxIndexBytes ? MaxIndexBytes - t : 0;
            }

            // The least recently used image but `keep` dropped; false when
            // there is none
            bool evict_one(const Image* keep) {
                auto oldest = images.end();
                for (auto i = images.begin(); i != images.end(); ++i) {
                    if (i->get() != keep && (oldest == images.end() || (*i)->last_use < (*oldest)->last_use)) {
                        oldest = i;
                    }
                }
                if (oldest == images.end()) {
                    return false;
                }
                images.erase(oldest);
                return true;
            }

            // Images dropped, the least used first, until `want` bytes are
            // free (or only `keep` is left)
            void make_room(const Image* keep, size_t want) {
                while (free_room() < want && evict_one(keep)) {
                }
            }

            void trim(const Image* keep) {
                while ((total() > MaxIndexBytes || images.size() > MaxImages) && evict_one(keep)) {
                }
            }
        };

        Cache& cache() {
            static Cache* c = new Cache();   // kept for the process: frames may be read by destructors at exit
            return *c;
        }

        // Where an address is: its image's path and load address
        struct Place {
            std::string path;
            uintptr_t base = 0;
            uintptr_t slide_base = 0;   // ELF: the bias; Mach-O: the header (the slide is found from __TEXT)
            bool elf = false;
        };

#if !defined(_WIN32)
#if !defined(__APPLE__)
        struct PhdrSearch {
            uintptr_t address;
            Place* place;
            bool found;
        };

        int phdr_one(dl_phdr_info* info, size_t, void* arg) {
            auto* s = static_cast<PhdrSearch*>(arg);
            for (int i = 0; i < info->dlpi_phnum; ++i) {
                const auto& p = info->dlpi_phdr[i];
                if (p.p_type == PT_LOAD && s->address >= info->dlpi_addr + p.p_vaddr && s->address < info->dlpi_addr + p.p_vaddr + p.p_memsz) {
                    s->place->path = info->dlpi_name && *info->dlpi_name ? info->dlpi_name : "/proc/self/exe";
                    s->place->slide_base = info->dlpi_addr;
                    s->found = true;
                    return 1;
                }
            }
            return 0;
        }
#endif

        bool find_place(uintptr_t address, Place& place) {
            Dl_info info;
            if (::dladdr(reinterpret_cast<void*>(address), &info) && info.dli_fname) {
                place.path = info.dli_fname;
                place.base = uintptr_t(info.dli_fbase);
                place.slide_base = place.base;
            }
#if !defined(__APPLE__)
            PhdrSearch s{address, &place, false};
            ::dl_iterate_phdr(&phdr_one, &s);
            place.elf = true;
            return s.found;
#else
            return !place.path.empty();
#endif
        }
#endif

        // The separate DWARF of an image: a dSYM of the same UUID (Mach-O);
        // the debug file of its build id or its debuglink (ELF)
        std::unique_ptr<Debug> separate_debug(const Image& image, const Debug& own, size_t limit) {
            std::vector<std::string> candidates;
            if (own.file.kind == detail::object::Kind::macho) {
                candidates.push_back(image.path + ".dSYM/Contents/Resources/DWARF/" + name_of(image.path));
            } else if (own.file.kind == detail::object::Kind::elf) {
                const std::string_view id = own.file.build_id;
                if (id.size() >= 2) {
                    static const char hex[] = "0123456789abcdef";
                    std::string text;
                    for (unsigned char c : id) {
                        text.push_back(hex[c >> 4]);
                        text.push_back(hex[c & 15]);
                    }
                    candidates.push_back("/usr/lib/debug/.build-id/" + text.substr(0, 2) + "/" + text.substr(2) + ".debug");
                }
                if (!own.file.debuglink.empty()) {
                    const std::string dir = directory_of(image.path);
                    const std::string link(own.file.debuglink);
                    candidates.push_back(dir + "/" + link);
                    candidates.push_back(dir + "/.debug/" + link);
                    candidates.push_back("/usr/lib/debug" + dir + "/" + link);
                }
            }
            for (const auto& c : candidates) {
                auto d = std::make_unique<Debug>();
                d->limit = limit;
                if (!d->open(c) || !d->has_dwarf) {
                    continue;
                }
                if (own.file.kind == detail::object::Kind::macho
                    && (!own.file.has_uuid || !d->file.has_uuid || std::memcmp(own.file.uuid, d->file.uuid, 16) != 0)) {
                    continue;   // another build's dSYM
                }
                return d;
            }
            return nullptr;
        }

        // The image of an address, opened and indexed on first use (under
        // the cache's mutex)
        Image* image_of(Cache& c, uintptr_t address) {
#if defined(_WIN32)
            (void)c;
            (void)address;
            return nullptr;
#else
            Place place;
            if (!find_place(address, place)) {
                return nullptr;
            }
            for (auto& i : c.images) {
                if (i->path == place.path && i->base == place.slide_base) {
                    i->last_use = ++c.clock;
                    return i.get();
                }
            }
            // a new image gets a quarter of the cache at least: the least used
            // images are dropped for it first
            c.make_room(nullptr, MaxIndexBytes / 4);
            auto image = std::make_unique<Image>();
            image->path = place.path;
            image->base = place.slide_base;
            image->own = std::make_unique<Debug>();
            image->own->limit = c.free_room();
            if (!image->own->open(place.path)) {
                image->own.reset();
            } else {
                if (image->own->file.kind == detail::object::Kind::macho) {
                    image->slide = uint64_t(place.slide_base) - image->own->file.text_address;
                } else {
                    image->slide = uint64_t(place.slide_base);
                }
                if (image->own->has_dwarf && !image->own->units.empty()) {
                    image->dwarf = image->own.get();
                } else {
                    const size_t used = image->own->bytes;
                    const size_t free = c.free_room();
                    image->separate = separate_debug(*image, *image->own, free > used ? free - used : 0);
                    image->dwarf = image->separate.get();
                }
            }
            image->last_use = ++c.clock;
            c.images.push_back(std::move(image));
            Image* kept = c.images.back().get();
            c.trim(kept);
            return kept;
#endif
        }

        // The object file of a debug map's entry, opened on first use
        Debug* map_object(Cache& c, Image& image, uint32_t index) {
            const auto& map = image.own->file.map;
            if (index >= map.objects.size()) {
                return nullptr;
            }
            const std::string path(map.objects[index]);
            for (auto& o : image.objects) {
                if (o.first == path) {
                    return o.second.get();
                }
            }
            auto d = std::make_unique<Debug>();
            d->limit = c.free_room();
            bool ok = false;
            const auto paren = path.find('(');
            if (paren != std::string::npos && path.back() == ')') {   // lib.a(member.o)
                auto archive = map_file(path.substr(0, paren));
                detail::object::Bytes member;
                if (archive->data && archive_member(*archive, path.substr(paren + 1, path.size() - paren - 2), member)) {
                    ok = d->open(path, &member);
                    image.archives.push_back(std::move(archive));
                }
            } else {
                ok = d->open(path);
            }
            image.objects.emplace_back(path, ok ? std::move(d) : nullptr);
            return image.objects.back().second.get();
        }

        // The file and line of a run-time address (a return address: the
        // call is the instruction before it)
        bool locate(uintptr_t address, std::string& path, uint32_t& line) {
            if (!address) {
                return false;
            }
#if defined(_WIN32)
            return locate_windows(address, path, line);
#endif
            Cache& c = cache();
            std::lock_guard<std::mutex> lock(c.mutex);
            Image* image = image_of(c, address - 1);
            if (!image || !image->own) {
                return false;
            }
            const uint64_t at = uint64_t(address - 1) - image->slide;
            // a question within the cache's room: the Debug's limit is what it
            // holds and what is free; a table refused for want of room is
            // asked again once the other images are dropped
            const auto ask = [&](Debug* d, uint64_t a) {
                d->limit = d->bytes + c.free_room();
                d->over = false;
                bool f = d->locate(a, path, line);
                if (!f && d->over && c.images.size() > 1) {
                    c.make_room(image, MaxIndexBytes);
                    d->limit = d->bytes + c.free_room();
                    d->over = false;
                    f = d->locate(a, path, line);
                }
                return f;
            };
            bool found = false;
            if (image->dwarf) {
                found = ask(image->dwarf, at);
            } else if (!image->own->file.map.functions.empty()) {
                // the debug map: the function holding the address, its object
                const auto& fns = image->own->file.map.functions;
                auto f = std::upper_bound(fns.begin(), fns.end(), at, [](uint64_t a, const detail::object::MapFunction& x) { return a < x.address; });
                if (f != fns.begin() && at < (f - 1)->address + (f - 1)->size) {
                    const auto& fn = *(f - 1);
                    if (Debug* object = map_object(c, *image, fn.object)) {
                        if (const auto* sym = detail::object::find_symbol(object->file, fn.name)) {
                            found = ask(object, sym->value + (at - fn.address));
                        }
                    }
                }
            }
            c.trim(image);
            return found;
        }

#if defined(_WIN32)
        // DbgHelp is not thread-safe: every call under one mutex, the
        // process's symbols loaded once (the image's PDB beside it)
        std::mutex& dbghelp_mutex() {
            static std::mutex* m = new std::mutex();
            return *m;
        }

        void dbghelp_ready() {
            static const bool ready = [] {
                ::SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
                return ::SymInitialize(::GetCurrentProcess(), nullptr, TRUE) != FALSE;
            }();
            (void)ready;
        }

        bool locate_windows(uintptr_t address, std::string& path, uint32_t& line) {
            std::lock_guard<std::mutex> lock(dbghelp_mutex());
            dbghelp_ready();
            IMAGEHLP_LINE64 l{};
            l.SizeOfStruct = sizeof l;
            DWORD displacement = 0;
            if (!::SymGetLineFromAddr64(::GetCurrentProcess(), DWORD64(address - 1), &displacement, &l) || !l.FileName) {
                return false;
            }
            path = l.FileName;
            line = l.LineNumber;
            return true;
        }

        std::string describe_windows(uintptr_t address) {
            std::lock_guard<std::mutex> lock(dbghelp_mutex());
            dbghelp_ready();
            alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 1024];
            auto* info = reinterpret_cast<SYMBOL_INFO*>(buffer);
            info->SizeOfStruct = sizeof(SYMBOL_INFO);
            info->MaxNameLen = 1024;
            DWORD64 displacement = 0;
            if (!::SymFromAddr(::GetCurrentProcess(), DWORD64(address - 1), &displacement, info)) {
                return {};
            }
            return std::string(info->Name, info->NameLen);
        }
#endif

        std::string demangle(std::string_view name) {
#if defined(_WIN32)
            return std::string(name);
#else
            std::string mangled(name);
            int status = 0;
            char* d = abi::__cxa_demangle(mangled.c_str(), nullptr, nullptr, &status);
            if (status == 0 && d) {
                std::string out(d);
                std::free(d);
                return out;
            }
            std::free(d);
            return mangled;
#endif
        }

        std::string describe(uintptr_t address) {
            if (!address) {
                return {};
            }
#if defined(_WIN32)
            return describe_windows(address);
#else
            std::string name;
            {
                Cache& c = cache();
                std::lock_guard<std::mutex> lock(c.mutex);
                Image* image = image_of(c, address - 1);
                if (image && image->own) {
                    const uint64_t at = uint64_t(address - 1) - image->slide;
                    // the debug map's function holding the address first (its
                    // size known); the symbol table's nearest symbol below it
                    // else, whose function ends nobody knows (a program linked
                    // with -x keeps no local symbol, and the nearest is another's)
                    std::string_view sym;
                    const auto& fns = image->own->file.map.functions;
                    auto f = std::upper_bound(fns.begin(), fns.end(), at, [](uint64_t a, const detail::object::MapFunction& x) { return a < x.address; });
                    if (f != fns.begin() && at < (f - 1)->address + (f - 1)->size) {
                        sym = (f - 1)->name;
                    } else if (fns.empty()) {
                        sym = image->own->symbol_at(at);
                    }
                    if (!sym.empty() && image->own->file.kind == detail::object::Kind::macho && sym.front() == '_') {
                        sym.remove_prefix(1);   // the C names' underscore of Mach-O
                    }
                    name = std::string(sym);
                }
            }
            if (name.empty()) {
                Dl_info info;
                if (::dladdr(reinterpret_cast<void*>(address - 1), &info) && info.dli_sname) {
                    name = info.dli_sname;
                }
            }
            return name.empty() ? name : demangle(name);
#endif
        }
    }

    detail::stacktrace_index::Probe detail::stacktrace_index::probe(object::Bytes file, const uint64_t* addresses, size_t count, size_t limit) {
        Debug d;
        d.limit = limit;
        Probe p;
        if (!d.open_bytes(file)) {
            p.bytes = d.bytes;
            return p;
        }
        const uint64_t budget = d.line_budget.left;
        for (size_t i = 0; i < count; ++i) {
            std::string path;
            uint32_t line = 0;
            p.found += d.locate(addresses[i], path, line) ? 1 : 0;
        }
        p.bytes = d.bytes;
        for (const auto& t : d.tables) {
            p.tables += t ? 1 : 0;
        }
        p.work = budget - d.line_budget.left;
        return p;
    }

    namespace {
        constinit std::atomic<detail::object::SectionDecompress> section_decompressor = {nullptr};
    }

    void detail::object::set_section_decompress(SectionDecompress f) noexcept {
        section_decompressor.store(f, std::memory_order_release);
    }

    auto detail::object::section_decompress() noexcept -> SectionDecompress {
        return section_decompressor.load(std::memory_order_acquire);
    }

    detail::object::Inflate detail::object::library_inflate() noexcept {
        return {section_decompress()};
    }

    stacktrace stacktrace::current(size_t skip, size_t max_depth) {
        uintptr_t frames[MaxDepth];
        const size_t n = walk(frames, skip, std::min(max_depth, MaxDepth));
        stacktrace t;
        if (n) {
            t._s = make_tracked<State>();
            t._s->frames.assign(frames, frames + n);
        }
        return t;
    }

    size_t stacktrace::size() const noexcept {
        return _s ? _s->frames.size() : 0;
    }

    stacktrace_entry stacktrace::operator[](size_t i) const noexcept {
        return _s && i < _s->frames.size() ? stacktrace_entry(_s->frames[i]) : stacktrace_entry();
    }

    stacktrace_entry stacktrace::at(size_t i) const {
        if (i >= size()) {
            throw out_of_range("sgcl::stacktrace::at");
        }
        return (*this)[i];
    }

    string stacktrace::to_string() const {
        std::string out;
        for (size_t i = 0; i < size(); ++i) {
            const stacktrace_entry e = (*this)[i];
            char head[48];
            std::snprintf(head, sizeof head, "#%zu 0x%016llx", i, static_cast<unsigned long long>(e.native_handle()));
            out += head;
            const std::string name(std::string_view(e.description()));
            if (!name.empty()) {
                out += ' ';
                out += name;
            }
            std::string path;
            uint32_t line = 0;
            if (locate(e.native_handle(), path, line) && !path.empty()) {
                out += " at ";
                out += path;
                out += ':';
                out += std::to_string(line);
            }
            out += '\n';
        }
        return string(out);
    }

    bool operator==(const stacktrace& a, const stacktrace& b) noexcept {
        const size_t n = a.size();
        if (n != b.size()) {
            return false;
        }
        for (size_t i = 0; i < n; ++i) {
            if (a[i] != b[i]) {
                return false;
            }
        }
        return true;
    }

    string stacktrace_entry::description() const {
        return string(describe(_address));
    }

    string stacktrace_entry::source_file() const {
        std::string path;
        uint32_t line = 0;
        return locate(_address, path, line) ? string(path) : string();
    }

    uint32_t stacktrace_entry::source_line() const {
        std::string path;
        uint32_t line = 0;
        return locate(_address, path, line) ? line : 0;
    }

    string stacktrace_entry::image() const {
#if defined(_WIN32)
        HMODULE module = nullptr;
        char path[MAX_PATH];
        if (_address && ::GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                             reinterpret_cast<LPCSTR>(_address - 1), &module)) {
            const DWORD n = ::GetModuleFileNameA(module, path, sizeof path);
            return string(std::string_view(path, n));
        }
        return {};
#else
        Dl_info info;
        if (_address && ::dladdr(reinterpret_cast<void*>(_address - 1), &info) && info.dli_fname) {
            return string(info.dli_fname);
        }
        return {};
#endif
    }
}
