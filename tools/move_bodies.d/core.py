# The core module's tables for tools/move_bodies.py (DESIGN 570/571)
# the engine's singletons: defined once, in the library, whatever their size
# (the collector itself is the library's own since the include diet, DESIGN
# 571 addendum: src/core/detail/collector.h, its bodies in
# src/core/detail/collector.cpp; the pools' mutex is a function of
# object_pool_allocator_base.cpp)
FORCE_MOVE = {
    "sgcl/core/detail/heap.h": ("instance",),
    # the constructor makes the Debug state of the library's build, which only
    # the library's sources see (src/core/detail/child_pointers_debug.h)
    "sgcl/core/detail/child_pointers.h": ("ChildPointers", "make", "remove"),
    # the thread registry: out of line already (the registration is the
    # first contact of a thread), state of the engine
    "sgcl/core/detail/thread.h": ("register_thread",),
}
# the library's private headers (src/) a source includes after its header:
# state the programs never see (DESIGN 571)
EXTRA_INCLUDES = {
    "sgcl/core/detail/child_pointers.h": ("src/core/detail/child_pointers_debug.h",),
}
# never moved (a reason each, reported): the name of a function or variable
KEEP = {
    # std::thread::id's constructor is not constexpr in libc++: no constinit
    "sgcl/core/detail/thread.h": ("main_thread_id",),
    # the pool's refill: on the allocation path once per word of 64 slots,
    # inlined there before (the codegen probe of tests_core and
    # tests_containers: the only call of a fast path into the library)
    "sgcl/core/detail/object_pool_allocator_base.h": ("_refill",),
}
PARENT = {}
HIDDEN = {}
# The frozen layouts (DESIGN 571 point 3), the asserts written by
# tools/layout_asserts.py: LAYOUT_STATES (header, the type as the layout dump
# names it, its name in the header), the classes of the engine, asserted
# inside the class (its private fields); LAYOUT_HANDLES (header, the type
# spelled in namespace sgcl), the public templates, one instantiation each
# at the end of their header
LAYOUT_STATES = [
    ("sgcl/core/detail/page.h", "sgcl::detail::Page", "Page"),
    ("sgcl/core/detail/metadata.h", "sgcl::detail::Metadata", "Metadata"),
    ("sgcl/core/detail/metadata.h", "sgcl::detail::TypeRecord", "TypeRecord"),
    ("sgcl/core/detail/metadata.h", "sgcl::detail::TypeConstants", "TypeConstants"),
    ("sgcl/core/detail/heap.h", "sgcl::detail::HeapGlobals", "HeapGlobals"),
    ("sgcl/core/detail/types.h", "sgcl::detail::StackRecord", "StackRecord"),
    ("sgcl/core/detail/types.h", "sgcl::detail::ThreadHead", "ThreadHead"),
    ("sgcl/core/detail/object_pool_allocator_base.h", "sgcl::detail::ObjectPoolAllocatorBase", "ObjectPoolAllocatorBase"),
    ("sgcl/core/detail/pointer.h", "sgcl::detail::Pointer", "Pointer"),
    ("sgcl/core/detail/cell_block.h", "sgcl::detail::CellBlock", "CellBlock"),
    ("sgcl/core/detail/page_allocator.h", "sgcl::detail::PageAllocator", "PageAllocator"),
    ("sgcl/core/detail/cell_allocator.h", "sgcl::detail::CellAllocator", "CellAllocator"),
    ("sgcl/core/detail/child_pointers.h", "sgcl::detail::ChildPointers", "ChildPointers"),
]
LAYOUT_HANDLES = [
    ("sgcl/core/tracked_ptr.h", "tracked_ptr<int>"),
    ("sgcl/core/weak_ptr.h", "weak_ptr<int>"),
    ("sgcl/core/unique_ptr.h", "unique_ptr<int>"),
    ("sgcl/core/root_ptr.h", "root_ptr<int>"),
    ("sgcl/core/box.h", "box<int>"),
    ("sgcl/core/field_list.h", "field_list::field"),
    ("sgcl/core/field_list.h", "field_list"),
    ("sgcl/core/mapper.h", "mapper_view<int>"),
    ("sgcl/core/mapper.h", "mapper<int>"),
    ("sgcl/core/mapper.h", "mapper_error"),
    ("sgcl/core/mapper.h", "field_options", "fields"),
    ("sgcl/core/box_ptr.h", "box_ptr<int>"),
    ("sgcl/core/atomic.h", "atomic<tracked_ptr<int>>"),
    ("sgcl/core/expiry_queue.h", "expiry_queue<int>"),
    ("sgcl/core/string.h", "string"),
    ("sgcl/core/slice.h", "slice<int>"),
    ("sgcl/core/detail/collected_array.h", "detail::CollectedArray<int>"),
    ("sgcl/core/vector.h", "vector<int>"),
    ("sgcl/core/deque.h", "deque<int>"),
    ("sgcl/core/list.h", "list<int>"),
    ("sgcl/core/forward_list.h", "forward_list<int>"),
    ("sgcl/core/map.h", "map<int, int>"),
    ("sgcl/core/set.h", "set<int>"),
    ("sgcl/core/sorted_map.h", "sorted_map<int, int>"),
    ("sgcl/core/sorted_set.h", "sorted_set<int>"),
    ("sgcl/core/function.h", "function<int(int)>"),
    ("sgcl/core/decision.h", "decision<int>"),
    ("sgcl/core/decision.h", "decision<void>"),
    ("sgcl/core/mdspan.h", "mdslice<double, 2>"),
    ("sgcl/core/inplace_vector.h", "inplace_vector<int, 4>"),
    ("sgcl/core/float16.h", "float16"),
    ("sgcl/core/float16.h", "bfloat16"),
    ("sgcl/core/stacktrace.h", "stacktrace"),
    ("sgcl/core/stacktrace.h", "stacktrace_entry"),
]
# The tables of the types (DESIGN 529, 571): made by the program's inline
# code (value_ops<T>, a view's entries) and read by the library's walks, and
# the other way round (a type the library describes, a view the library
# builds): one layout on both sides. The asserts of value_ops.h's types stand
# in mapper.h, which every format includes: core.h's budget (572) has no room
# for their 120 lines
LAYOUT_STRUCTS = [
    ("sgcl/core/mapper.h", "detail::ValueOps"),
    ("sgcl/core/mapper.h", "detail::FieldConstraint"),
    ("sgcl/core/mapper.h", "detail::MapperEntry"),
    ("sgcl/core/mapper.h", "detail::MapperAccessor"),
    ("sgcl/core/mapper.h", "detail::NameIndex"),
    ("sgcl/core/mapper.h", "detail::MapperTable"),
    ("sgcl/core/mapper.h", "detail::MapperStateHead"),
    ("sgcl/core/mapper.h", "detail::CallView"),
    ("sgcl/core/mapper.h", "detail::ViewLink"),
    # returned through _statistics up to the caller's size: a growth is a
    # decision, fields only at the end (DESIGN 1161)
    ("sgcl/core/collector.h", "collector::statistics"),
]
