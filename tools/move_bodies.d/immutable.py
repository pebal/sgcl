# The immutable module's tables for tools/move_bodies.py (DESIGN 570/571)
# No HIDDEN: every type is a template (its layout is the program's). The
# layout of one instantiation each is frozen (DESIGN 571 point 3), the
# asserts written by tools/layout_asserts.py from LAYOUT_HANDLES: (header,
# one instantiation spelled in namespace sgcl), at the header's end
LAYOUT_HANDLES = [
    ("sgcl/immutable/vector.h", "immutable::vector<int>"),
    ("sgcl/immutable/list.h", "immutable::list<int>"),
    ("sgcl/immutable/map.h", "immutable::map<int, int>"),
    ("sgcl/immutable/set.h", "immutable::set<int>"),
]
