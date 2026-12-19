//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The rebalancing of the red-black trees (sgcl/core/detail/rb_tree.h): one
// body for every tree, kept in the library (DESIGN 572: compile time).
//
// Written from the textbook definition (Cormen, Leiserson, Rivest, Stein,
// "Introduction to Algorithms", ch. 13): the rotations, the repair after an
// insertion and the removal with its repair. Adapted to this tree's shape:
// null children instead of a sentinel (the removal carries the parent of the
// possibly null node it repairs from), and the header node in the place of
// the root's parent (the header's parent is the root, its left and right the
// extremes).
//
// The order of the stores: every link is a tracked pointer and the collector
// may start a cycle between any two stores, while the nodes being moved are
// held only in registers, which it does not see. So each relinking first
// hangs the node that moves up into its new place and only then lets go of
// the old links: at every step each node of the tree is reachable from the
// header through child or parent links.
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/rb_tree.h>

#include <utility>

namespace sgcl::inline v1::detail {
    namespace {
        using Node = RbNodeBase;

        SGCL_INLINE_HOT bool is_black(const Node* n) noexcept {
            return !n || !n->red;
        }

        // The link that holds `old` from above (its parent's child link, or
        // the header's root link) made to hold `now`; old's own parent link
        // is not touched
        SGCL_INLINE_HOT void replace_in_parent(Node* old, Node* now, Node* header) noexcept {
            Node* up = old->parent.get();
            if (up == header) {   // first: the header's left may be the root too
                header->parent.reset(now);
            } else if (up->left.get() == old) {
                up->left.reset(now);
            } else {
                up->right.reset(now);
            }
        }

        // x goes down to the left, its right child r comes up in its place;
        // r's left subtree moves over to x's right
        SGCL_INLINE_HOT void turn_left(Node* x, Node* header) noexcept {
            Node* r = x->right.get();
            Node* inner = r->left.get();
            Node* up = x->parent.get();
            replace_in_parent(x, r, header);   // x still reachable: r's parent link
            x->right.reset(inner);             // inner still reachable: r's left
            r->left.reset(x);
            if (inner) {
                inner->parent.reset(x);
            }
            r->parent.reset(up);
            x->parent.reset(r);
        }

        // The mirror image: x goes down to the right, its left child comes up
        SGCL_INLINE_HOT void turn_right(Node* x, Node* header) noexcept {
            Node* l = x->left.get();
            Node* inner = l->right.get();
            Node* up = x->parent.get();
            replace_in_parent(x, l, header);
            x->left.reset(inner);
            l->right.reset(x);
            if (inner) {
                inner->parent.reset(x);
            }
            l->parent.reset(up);
            x->parent.reset(l);
        }

        // A new red node x below a red parent: recolour while the uncle is
        // red (the violation moves two levels up), otherwise one or two
        // rotations end it. The parent of a red node is never the root, so
        // the grandparent is a real node.
        void repair_after_insert(Node* x, Node* header) noexcept {
            while (x != header->parent.get() && x->parent->red) {
                Node* p = x->parent.get();
                Node* g = p->parent.get();
                if (p == g->left.get()) {
                    Node* uncle = g->right.get();
                    if (!is_black(uncle)) {
                        p->red = false;
                        uncle->red = false;
                        g->red = true;
                        x = g;
                        continue;
                    }
                    if (x == p->right.get()) {   // the inner grandchild: made the outer one
                        turn_left(p, header);
                        std::swap(x, p);
                    }
                    p->red = false;
                    g->red = true;
                    turn_right(g, header);
                } else {
                    Node* uncle = g->left.get();
                    if (!is_black(uncle)) {
                        p->red = false;
                        uncle->red = false;
                        g->red = true;
                        x = g;
                        continue;
                    }
                    if (x == p->left.get()) {
                        turn_right(p, header);
                        std::swap(x, p);
                    }
                    p->red = false;
                    g->red = true;
                    turn_left(g, header);
                }
                break;   // after the rotations the subtree's top is black
            }
            header->parent->red = false;
        }

        // The subtree at x (null allowed, its parent xp) is one black short
        // of its sibling's. Push the deficit up while the sibling and both
        // its children are black; a red sibling is first rotated above xp
        // (the new sibling is black); a sibling with a red child pays the
        // deficit with one or two rotations. The sibling exists: its side
        // has a black height of at least one.
        void repair_after_erase(Node* x, Node* xp, Node* header) noexcept {
            while (x != header->parent.get() && is_black(x)) {
                if (x == xp->left.get()) {
                    Node* s = xp->right.get();
                    if (s->red) {
                        s->red = false;
                        xp->red = true;
                        turn_left(xp, header);
                        s = xp->right.get();
                    }
                    if (is_black(s->left.get()) && is_black(s->right.get())) {
                        s->red = true;
                        x = xp;
                        xp = xp->parent.get();
                        continue;
                    }
                    if (is_black(s->right.get())) {   // the near child red: made the far one
                        s->left->red = false;
                        s->red = true;
                        turn_right(s, header);
                        s = xp->right.get();
                    }
                    s->red = xp->red;
                    xp->red = false;
                    s->right->red = false;
                    turn_left(xp, header);
                } else {
                    Node* s = xp->left.get();
                    if (s->red) {
                        s->red = false;
                        xp->red = true;
                        turn_right(xp, header);
                        s = xp->left.get();
                    }
                    if (is_black(s->left.get()) && is_black(s->right.get())) {
                        s->red = true;
                        x = xp;
                        xp = xp->parent.get();
                        continue;
                    }
                    if (is_black(s->left.get())) {
                        s->right->red = false;
                        s->red = true;
                        turn_left(s, header);
                        s = xp->left.get();
                    }
                    s->red = xp->red;
                    xp->red = false;
                    s->left->red = false;
                    turn_right(xp, header);
                }
                return;   // the deficit is paid; the root did not change colour
            }
            if (x) {
                x->red = false;
            }
        }
    }

    void rb_rotate_left(RbNodeBase* x, RbNodeBase* header) noexcept {
        turn_left(x, header);
    }

    void rb_rotate_right(RbNodeBase* x, RbNodeBase* header) noexcept {
        turn_right(x, header);
    }

    void rb_insert_and_rebalance(bool insert_left, RbNodeBase* x, RbNodeBase* p, RbNodeBase* header) noexcept {
        // A node may come from another tree (merge) with its old links; a
        // new one has none, and is spared the stores
        if (x->left) {
            x->left.reset();
        }
        if (x->right) {
            x->right.reset();
        }
        x->red = true;
        x->parent.reset(p);
        if (p == header) {   // the first node: the root and both extremes
            header->parent.reset(x);
            header->left.reset(x);
            header->right.reset(x);
            x->red = false;
            return;
        }
        if (insert_left) {
            p->left.reset(x);
            if (p == header->left.get()) {
                header->left.reset(x);
            }
        } else {
            p->right.reset(x);
            if (p == header->right.get()) {
                header->right.reset(x);
            }
        }
        repair_after_insert(x, header);
    }

    void rb_rebalance_for_erase(RbNodeBase* z, RbNodeBase* header) noexcept {
        Node* zl = z->left.get();
        Node* zr = z->right.get();
        Node* zp = z->parent.get();

        // The extremes first: the leftmost has no left child, so its
        // successor is the smallest of its right subtree or its parent
        // (the header, when z is the last node); the mirror for the right
        if (header->left.get() == z) {
            header->left.reset(zr ? rb_minimum(zr) : zp);
        }
        if (header->right.get() == z) {
            header->right.reset(zl ? rb_maximum(zl) : zp);
        }

        Node* x;          // the node that takes the removed one's place below
        Node* xp;         // its parent (x may be null)
        bool lost_black;  // a black node left its path
        if (!zl || !zr) {
            // At most one child: it takes z's place
            x = zl ? zl : zr;
            xp = zp;
            lost_black = !z->red;
            replace_in_parent(z, x, header);
            if (x) {
                x->parent.reset(zp);
            }
        } else {
            // Two children: z's successor y (the smallest of the right
            // subtree, no left child) takes z's place and colour; y's right
            // child takes y's old place
            Node* y = rb_minimum(zr);
            x = y->right.get();
            lost_black = !y->red;
            replace_in_parent(z, y, header);   // y hangs in z's place first
            y->left.reset(zl);
            if (y == zr) {
                xp = y;
            } else {
                xp = y->parent.get();
                xp->left.reset(x);   // y is its parent's left child
                if (x) {
                    x->parent.reset(xp);
                }
                y->right.reset(zr);
                zr->parent.reset(y);
            }
            zl->parent.reset(y);
            y->parent.reset(zp);
            y->red = z->red;
        }
        if (lost_black) {
            repair_after_erase(x, xp, header);
        }
    }
}
