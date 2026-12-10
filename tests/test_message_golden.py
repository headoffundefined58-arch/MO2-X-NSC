#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""messageInfo 文本错回归测试（4.6.4）。

根因：碎片 messageInfo 的字符串指针是「相对本记录字段」偏移（与基表同），
旧版 normalizeMessageFragment() 误把它当「相对池基准」重定，导致字符串
前移若干字节（Power Arc→ower Arc、Here we go! Kurama!→e we go! Kurama!）。

本测试用官方 OpenFile 语义（le32(ptr+fo)+ptr+fo）解析九尾鸣人碎片，断言
15 条文本与黄金产物逐字节一致；再用整表重建复现，断言 records+pool 区
与 NSC 2.0.1.1 黄金产物完全一致（仅 4 个加载器忽略的不透明校验字除外）。

运行：python tests/test_message_golden.py [mod-tools 根目录]
（无外部依赖，仅用标准库；路径默认相对脚本所在的 ../../ 推断。）
"""
import os, struct, sys

# 黄金期望：九尾鸣人(eng) messageInfo 碎片 15 条 MainText（官方 OpenFile 解码结果）
EXPECTED_MAIN = [
    b'Naruto Uzumaki',
    b'Naruto (Kurama Chakra Mode)',
    b'Planet Rasengan',
    b'Tailed Beast Flash Bullet',
    b'Super Mini Tailed Beast Bomb',
    b'Wind Style: Repeated Rasen Shuriken',
    b'Tailed Beast Bomb',
    b'True Wind Style: Rasen Shuriken',
    b'Normal',
    b'Kurama Chakra Mode',
    b'w/o Headband',
    b'Power Arc',
    b'Here we go! Kurama!',
    b'Tailed Beast Boooomb!',
    b'Wind Style! Rasen Shuriken!',
]
EXPECTED_CRC = [
    '2769eec0','d210c2f5','6f68e618','30fc18f4','2a8edf4b','555435d6','65c86824',
    'fccfa552','4e72fb84','e4abb3d6','3433dfa4','4d4eedd5','d1d617e2','66cbd6e6','bc7a4c8b',
]
REC = 0x30
SFIELDS = [0x08, 0x10, 0x18]

def be32(b, o): return struct.unpack_from('>I', b, o)[0]
def le32(b, o): return struct.unpack_from('<I', b, o)[0] if o + 4 <= len(b) else 0
def p32(v): return struct.pack('<I', v & 0xffffffff)
def putle(buf, o, v):
    for k in range(4): buf[o+k] = (v >> (8*k)) & 0xff
def putbe(buf, o, v):
    for k in range(4): buf[o+k] = (v >> (8*(3-k))) & 0xff

def sof_of(b): return 0x44 + be32(b, 16)

def decode(b, normalize=False, bias=0):
    sof = sof_of(b); n = le32(b, sof + 4)
    recs = []
    for i in range(n):
        p = sof + 0x10 + i * REC
        raw = bytearray(b[p:p+REC])
        strs = []
        for fo in SFIELDS:
            off = le32(raw, fo)
            eff = (bias + off) if (normalize and off) else off
            if normalize: putle(raw, fo, eff)
            if not eff:
                strs.append(b''); continue
            a = p + fo + eff
            z = b.find(b'\0', a) if 0 <= a < len(b) else -1
            strs.append(b[a:z] if z >= 0 else b'')
        recs.append((raw, strs))
    return sof, n, recs

def rebuild(base_b, frag_b):
    bsof, bn, brecs = decode(base_b)
    _, _, frecs = decode(frag_b)
    merged = brecs + frecs
    newN = len(merged)
    new_entries = bsof + 0x10
    new_pool_start = new_entries + newN * REC
    pool = bytearray(); rec_bytes = bytearray(newN * REC)
    for i, (raw, strs) in enumerate(merged):
        ro = i * REC
        rec_bytes[ro:ro+REC] = b'\0' * REC
        rec_bytes[ro:ro+4] = raw[0:4]
        rec_bytes[ro+0x24] = 0xFF; rec_bytes[ro+0x25] = 0xFF
        rec_bytes[ro+0x26:ro+0x28] = raw[0x26:0x28]
        rec_bytes[ro+0x28:ro+0x2A] = raw[0x28:0x2A]
        rec_bytes[ro+0x2A] = raw[0x2A]
        for k, fo in enumerate(SFIELDS):
            s = strs[k]
            if not s: continue
            f = new_pool_start + len(pool) - (new_entries + i * REC + fo)
            rec_bytes[ro+fo:ro+fo+4] = p32(f)
            pool += s + b'\0'
    out = bytearray(base_b[:new_entries]); out += rec_bytes; out += pool; out += base_b[-20:]
    putle(out, bsof + 4, newN)
    old_pool_len = (len(base_b) - 20) - (bsof + 0x10 + bn * REC)
    dlen = len(pool) - old_pool_len + (newN - bn) * REC
    for o in (bsof - 0x10, bsof - 0x04):
        v = be32(out, o)
        putbe(out, o, (v & 0xff000000) | (((v & 0x00ffffff) + dlen) & 0x00ffffff))
    return bytes(out)

def main():
    # 默认根 = 脚本 ../../.. = MO2 实例根（E:/MO2（2.5.2）），
    # 其下 nsc-toolchain/、NARUTO X BORUTO/mods/、mod-tools/analysis/ 并列。
    default_root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    root = sys.argv[1] if len(sys.argv) > 1 else default_root
    base = os.path.join(root, 'nsc-toolchain/ParamFiles/NSC/message/WIN64/eng/messageInfo.bin.xfbin')
    frag = os.path.join(root, 'NARUTO X BORUTO/mods/Naruto Uzumaki/Characters/9nrq/data/message/WIN64/eng/messageInfo.bin.xfbin')
    gold = os.path.join(root, 'mod-tools/analysis/golden_2011_param/data/message/WIN64/eng/messageInfo.bin.xfbin')
    for p in (base, frag, gold):
        assert os.path.isfile(p), 'missing ' + p

    # 1) 碎片用官方 OpenFile 语义解码（不归一化）——文本必须完整
    _, _, frecs = decode(open(frag, 'rb').read())
    assert len(frecs) == 15, 'frag entry count %d' % len(frecs)
    for i, ((raw, strs), want) in enumerate(zip(frecs, EXPECTED_MAIN)):
        assert strs[2] == want, 'frag[%d] main %r != %r' % (i, strs[2], want)
        assert raw[0:4].hex() == EXPECTED_CRC[i], 'frag[%d] crc mismatch' % i
    print('PASS fragment 15 strings byte-exact (no normalize)')

    # 2) 证明归一化会破坏文本（回归护栏）
    frag_b = open(frag, 'rb').read()
    pool_start = sof_of(frag_b) + 0x10 + 15 * REC
    allv = [le32(r, fo) for (r, _) in frecs for fo in SFIELDS if le32(r, fo)]
    bias = pool_start - min(allv)
    _, _, bad = decode(frag_b, normalize=True, bias=bias)
    assert bad[11][1][2] != b'Power Arc', 'normalize unexpectedly kept power arc'
    print('PASS normalize path reproduces the bug (guard)')

    # 3) 整表重建 records+pool 与黄金逐字节一致
    out = rebuild(open(base, 'rb').read(), frag_b)
    gold_b = open(gold, 'rb').read()
    assert len(out) == len(gold_b), 'size %d != %d' % (len(out), len(gold_b))
    sof = sof_of(gold_b)
    region = slice(sof, len(gold_b) - 20)
    assert out[region] == gold_b[region], 'records+pool differs from golden'
    diff = [i for i in range(len(out)) if out[i] != gold_b[i]]
    assert len(diff) == 4, 'expected 4 opaque checksum bytes, got %d' % len(diff)
    print('PASS rebuild records+pool byte-exact vs golden (%d opaque words ignored)' % len(diff))

if __name__ == '__main__':
    main()
