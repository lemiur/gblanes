//! Persistent map from `u32` to `u32` (big-endian Patricia trie).
//!
//! Every scope, edge and call site keeps a snapshot of virtual memory, so
//! snapshots have to be cheap to copy, and two snapshots with a common history
//! have to be cheap to compare. Both follow from structural sharing: the shape
//! of the trie depends only on its keys, so equal subtrees can be skipped by
//! comparing pointers.

use std::rc::Rc;

enum Node {
    Leaf(u32, u32),
    Branch { prefix: u32, bit: u32, left: Rc<Node>, right: Rc<Node> },
}

#[derive(Clone, Default)]
pub struct PMap(Option<Rc<Node>>);

/// The bits of `key` above `bit`.
fn prefix_of(key: u32, bit: u32) -> u32 {
    key & !(bit | (bit - 1))
}

fn join(k1: u32, n1: Rc<Node>, k2: u32, n2: Rc<Node>) -> Rc<Node> {
    let bit = 1u32 << (31 - (k1 ^ k2).leading_zeros());
    let prefix = prefix_of(k1, bit);
    let (left, right) = if k1 & bit == 0 { (n1, n2) } else { (n2, n1) };
    Rc::new(Node::Branch { prefix, bit, left, right })
}

fn insert(node: &Rc<Node>, key: u32, val: u32) -> Rc<Node> {
    match &**node {
        Node::Leaf(k, v) => {
            if *k == key {
                if *v == val { node.clone() } else { Rc::new(Node::Leaf(key, val)) }
            } else {
                join(key, Rc::new(Node::Leaf(key, val)), *k, node.clone())
            }
        }
        Node::Branch { prefix, bit, left, right } => {
            if prefix_of(key, *bit) != *prefix {
                return join(key, Rc::new(Node::Leaf(key, val)), *prefix, node.clone());
            }
            let (old, is_left) = if key & bit == 0 { (left, true) } else { (right, false) };
            let new = insert(old, key, val);
            if Rc::ptr_eq(&new, old) {
                return node.clone();
            }
            let (l, r) = if is_left { (new, right.clone()) } else { (left.clone(), new) };
            Rc::new(Node::Branch { prefix: *prefix, bit: *bit, left: l, right: r })
        }
    }
}

fn remove(node: &Rc<Node>, key: u32) -> Option<Rc<Node>> {
    match &**node {
        Node::Leaf(k, _) => if *k == key { None } else { Some(node.clone()) },
        Node::Branch { prefix, bit, left, right } => {
            if prefix_of(key, *bit) != *prefix {
                return Some(node.clone());
            }
            let (old, other, is_left) =
                if key & bit == 0 { (left, right, true) } else { (right, left, false) };
            match remove(old, key) {
                None => Some(other.clone()),
                Some(new) if Rc::ptr_eq(&new, old) => Some(node.clone()),
                Some(new) => {
                    let (l, r) =
                        if is_left { (new, other.clone()) } else { (other.clone(), new) };
                    Some(Rc::new(Node::Branch { prefix: *prefix, bit: *bit, left: l, right: r }))
                }
            }
        }
    }
}

fn each(node: &Node, f: &mut dyn FnMut(u32, u32)) {
    match node {
        Node::Leaf(k, v) => f(*k, *v),
        Node::Branch { left, right, .. } => {
            each(left, f);
            each(right, f);
        }
    }
}

type DiffFn<'a> = &'a mut dyn FnMut(u32, Option<u32>, Option<u32>);

fn diff(a: &Rc<Node>, b: &Rc<Node>, f: DiffFn) {
    if Rc::ptr_eq(a, b) {
        return;
    }
    match (&**a, &**b) {
        (Node::Leaf(k, v), _) => {
            let mut found = false;
            each(b, &mut |k2, v2| {
                if k2 == *k {
                    found = true;
                    if v2 != *v { f(k2, Some(*v), Some(v2)); }
                } else {
                    f(k2, None, Some(v2));
                }
            });
            if !found { f(*k, Some(*v), None); }
        }
        (_, Node::Leaf(..)) => diff(b, a, &mut |k, x, y| f(k, y, x)),
        (
            Node::Branch { prefix: p1, bit: b1, left: l1, right: r1 },
            Node::Branch { prefix: p2, bit: b2, left: l2, right: r2 },
        ) => {
            if b1 == b2 && p1 == p2 {
                diff(l1, l2, f);
                diff(r1, r2, f);
            } else if b1 > b2 && prefix_of(*p2, *b1) == *p1 {
                let (same, other) = if p2 & b1 == 0 { (l1, r1) } else { (r1, l1) };
                diff(same, b, f);
                each(other, &mut |k, v| f(k, Some(v), None));
            } else if b2 > b1 && prefix_of(*p1, *b2) == *p2 {
                diff(b, a, &mut |k, x, y| f(k, y, x));
            } else {
                each(a, &mut |k, v| f(k, Some(v), None));
                each(b, &mut |k, v| f(k, None, Some(v)));
            }
        }
    }
}

/// The shape of a trie depends only on its keys, so equal maps match node by
/// node.
fn same(a: &Rc<Node>, b: &Rc<Node>) -> bool {
    if Rc::ptr_eq(a, b) {
        return true;
    }
    match (&**a, &**b) {
        (Node::Leaf(k1, v1), Node::Leaf(k2, v2)) => k1 == k2 && v1 == v2,
        (
            Node::Branch { prefix: p1, bit: b1, left: l1, right: r1 },
            Node::Branch { prefix: p2, bit: b2, left: l2, right: r2 },
        ) => p1 == p2 && b1 == b2 && same(l1, l2) && same(r1, r2),
        _ => false,
    }
}

/// All of `a` overlaid with `b`. Reuses whole subtrees of either wherever it
/// can, so that maps built from the same parts keep comparing quickly.
fn union(a: &Rc<Node>, b: &Rc<Node>) -> Rc<Node> {
    if Rc::ptr_eq(a, b) {
        return b.clone();
    }
    match (&**a, &**b) {
        (_, Node::Leaf(k, v)) => insert(a, *k, *v),
        (Node::Leaf(k, v), _) => {
            if get(b, *k).is_some() { b.clone() } else { insert(b, *k, *v) }
        }
        (
            Node::Branch { prefix: p1, bit: b1, left: l1, right: r1 },
            Node::Branch { prefix: p2, bit: b2, left: l2, right: r2 },
        ) => {
            if b1 == b2 && p1 == p2 {
                let (l, r) = (union(l1, l2), union(r1, r2));
                if Rc::ptr_eq(&l, l2) && Rc::ptr_eq(&r, r2) { return b.clone(); }
                if Rc::ptr_eq(&l, l1) && Rc::ptr_eq(&r, r1) { return a.clone(); }
                Rc::new(Node::Branch { prefix: *p1, bit: *b1, left: l, right: r })
            } else if b1 > b2 && prefix_of(*p2, *b1) == *p1 {
                let (l, r) = if p2 & b1 == 0 { (union(l1, b), r1.clone()) } else { (l1.clone(), union(r1, b)) };
                if Rc::ptr_eq(&l, l1) && Rc::ptr_eq(&r, r1) { return a.clone(); }
                Rc::new(Node::Branch { prefix: *p1, bit: *b1, left: l, right: r })
            } else if b2 > b1 && prefix_of(*p1, *b2) == *p2 {
                let (l, r) = if p1 & b2 == 0 { (union(a, l2), r2.clone()) } else { (l2.clone(), union(a, r2)) };
                if Rc::ptr_eq(&l, l2) && Rc::ptr_eq(&r, r2) { return b.clone(); }
                Rc::new(Node::Branch { prefix: *p2, bit: *b2, left: l, right: r })
            } else {
                join(*p1, a.clone(), *p2, b.clone())
            }
        }
    }
}

fn get(node: &Rc<Node>, key: u32) -> Option<u32> {
    let mut node = node;
    loop {
        match &**node {
            Node::Leaf(k, v) => return if *k == key { Some(*v) } else { None },
            Node::Branch { bit, left, right, .. } => node = if key & bit == 0 { left } else { right },
        }
    }
}

impl PMap {
    /// Overlay `other` on top of this map.
    pub fn overlay(&mut self, other: &PMap) {
        self.0 = match (&self.0, &other.0) {
            (Some(a), Some(b)) => Some(union(a, b)),
            (a, b) => b.clone().or_else(|| a.clone()),
        };
    }

    pub fn is_empty(&self) -> bool { self.0.is_none() }

    pub fn get(&self, key: u32) -> Option<u32> {
        get(self.0.as_ref()?, key)
    }

    pub fn insert(&mut self, key: u32, val: u32) {
        self.0 = Some(match &self.0 {
            None => Rc::new(Node::Leaf(key, val)),
            Some(n) => insert(n, key, val),
        });
    }

    pub fn remove(&mut self, key: u32) {
        if let Some(n) = &self.0 {
            self.0 = remove(n, key);
        }
    }

    pub fn each(&self, mut f: impl FnMut(u32, u32)) {
        if let Some(n) = &self.0 {
            each(n, &mut f);
        }
    }

    /// Call `f(key, left, right)` for every key whose value differs.
    pub fn diff(&self, other: &PMap, mut f: impl FnMut(u32, Option<u32>, Option<u32>)) {
        match (&self.0, &other.0) {
            (None, None) => {}
            (Some(a), None) => each(a, &mut |k, v| f(k, Some(v), None)),
            (None, Some(b)) => each(b, &mut |k, v| f(k, None, Some(v))),
            (Some(a), Some(b)) => diff(a, b, &mut f),
        }
    }

    pub fn same_root(&self, other: &PMap) -> bool {
        match (&self.0, &other.0) {
            (None, None) => true,
            (Some(a), Some(b)) => Rc::ptr_eq(a, b),
            _ => false,
        }
    }
}

impl PartialEq for PMap {
    fn eq(&self, other: &PMap) -> bool {
        if self.same_root(other) {
            return true;
        }
        match (&self.0, &other.0) {
            (Some(a), Some(b)) => same(a, b),
            _ => false,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::BTreeMap;

    /// Drive the trie and a `BTreeMap` with the same pseudo-random operations.
    #[test]
    fn behaves_like_a_btreemap() {
        let mut seed = 12345u32;
        let mut next = move || {
            seed ^= seed << 13;
            seed ^= seed >> 17;
            seed ^= seed << 5;
            seed
        };
        let (mut a, mut ma) = (PMap::default(), BTreeMap::new());
        let (mut b, mut mb) = (PMap::default(), BTreeMap::new());
        for i in 0..20_000 {
            let r = next();
            let key = if r & 1 == 0 { next() % 300 } else { 0x8000_0000 | (next() % 300) };
            let val = next() % 4;
            let (p, m) = if r & 2 == 0 { (&mut a, &mut ma) } else { (&mut b, &mut mb) };
            if r & 12 == 0 {
                p.remove(key);
                m.remove(&key);
            } else {
                p.insert(key, val);
                m.insert(key, val);
            }
            if i == 10_000 {
                b = a.clone();
                mb = ma.clone();
            }
            assert_eq!(p_get(&a, key), ma.get(&key).copied());
        }
        let mut got = BTreeMap::new();
        a.diff(&b, |k, x, y| { assert!(got.insert(k, (x, y)).is_none()); });
        let mut want = BTreeMap::new();
        for k in ma.keys().chain(mb.keys()) {
            let (x, y) = (ma.get(k).copied(), mb.get(k).copied());
            if x != y { want.insert(*k, (x, y)); }
        }
        assert_eq!(got, want);
        assert_eq!(a == b, ma == mb);
        let mut both = a.clone();
        both.overlay(&b);
        let mut want = ma.clone();
        want.extend(&mb);
        let mut got = BTreeMap::new();
        both.each(|k, v| { got.insert(k, v); });
        assert_eq!(got, want);
        for &k in want.keys() { assert_eq!(both.get(k), want.get(&k).copied()); }
    }

    fn p_get(p: &PMap, k: u32) -> Option<u32> { p.get(k) }
}
