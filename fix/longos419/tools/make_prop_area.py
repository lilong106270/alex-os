#!/usr/bin/env python3
"""Build a legacy single-file Android prop_area image (the format bionic's
ContextsPreSplit mmaps from /dev/__properties__).

Grounded in AOSP android13 bionic sources (prop_area.h/.cpp, prop_info.h):
  header 128B: bytes_used u32, serial u32, magic 0x504f5250 'PROP',
               version 0xfc6ed0ab, reserved[28]
  ALL offsets are relative to data_ (right after the header), NOT the file.
  prop_bt (20B): {namelen, prop, left, right, children} data-relative u32
               offsets, then segment name + NUL; allocation 4-aligned.
               Root node at data offset 0 (namelen 0). Sibling BST order is
               cmp_prop_name: LENGTH first, then strncmp.
  prop_info (96B + name): {serial u32, value[92], name[]} - serial =
               (valuelen << 24) for short values; is_long = serial & (1<<16).
  map_fd_ro also rejects the area unless the file is root-owned and not
               group/other-writable (the guest stat layer guarantees that).
"""
import struct

PROPS = {
    "ro.build.version.sdk": "33",
    "ro.build.version.release": "13",
    "ro.build.version.codename": "REL",
    "ro.build.id": "ALEX13",
    "ro.build.type": "userdebug",
    "ro.product.brand": "AlexOS",
    "ro.product.manufacturer": "AlexOS",
    "ro.product.model": "Alex OS Android Layer",
    "ro.product.device": "alexos",
    "ro.product.name": "alexos",
    "ro.hardware": "alexos",
    "ro.debuggable": "1",
    "ro.secure": "0",
    "persist.sys.timezone": "Asia/Shanghai",
}

class Node:
    __slots__ = ("seg", "value", "children")
    def __init__(self, seg):
        self.seg = seg; self.value = None; self.children = {}

def _key(seg):
    return (len(seg), seg)

def build(props):
    root = Node("")
    for name in sorted(props):
        cur = root
        for seg in name.split("."):
            cur = cur.children.setdefault(seg, Node(seg))
        cur.value = (name, props[name])
    data = bytearray()
    def alloc(n):
        off = len(data)
        data.extend(b"\0" * n)
        while len(data) % 4: data.append(0)
        return off
    def write_info(name, value):
        off = alloc(96 + len(name) + 1)
        struct.pack_into("<I", data, off, (len(value) << 24))
        vb = value.encode(); data[off + 4: off + 4 + len(vb)] = vb
        nb = name.encode(); data[off + 96: off + 96 + len(nb)] = nb
        return off
    def write_bst(nodes):
        """nodes: sorted by (len, name) at one trie level; returns data offset."""
        if not nodes: return 0
        mid = len(nodes) // 2
        nd = nodes[mid]
        off = alloc(20 + len(nd.seg) + 1)
        data[off + 20: off + 20 + len(nd.seg)] = nd.seg.encode()
        prop = write_info(*nd.value) if nd.value else 0
        kids = sorted(nd.children.values(), key=lambda n: _key(n.seg))
        child = write_bst(kids) if kids else 0
        left = write_bst(nodes[:mid])
        right = write_bst(nodes[mid + 1:])
        struct.pack_into("<IIIII", data, off, len(nd.seg), prop, left, right, child)
        return off
    root_off = alloc(20)
    assert root_off == 0
    kids = sorted(root.children.values(), key=lambda n: _key(n.seg))
    struct.pack_into("<I", data, 16, write_bst(kids))
    hdr = bytearray(128)
    struct.pack_into("<IIII", hdr, 0, len(data), 0, 0x504F5250, 0xFC6ED0AB)
    img = bytes(hdr) + bytes(data)
    img += b"\0" * ((4096 - len(img) % 4096) % 4096)
    return img

if __name__ == "__main__":
    import sys
    img = build(PROPS)
    open(sys.argv[1], "wb").write(img)
    print(f"prop_area: {len(img)} bytes, {len(PROPS)} properties")
