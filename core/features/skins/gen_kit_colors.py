"""regen kit_colors.inc: paint kit id -> the kit's g_vColor0..3 (menu "custom color" starts from these, n_skins::get_actual_colors).

cs2 items_game has no color0..3 any more. kit -> vcompmat (composite_material_path, else weapons/paints/legacy/<name>.vcompmat,
the path BuildModernWeaponSkinMaterial builds) -> its "paint" SPECIFIC_MATERIAL container -> that .vmat_c m_vectorParams.
KV3 v5 binary decoder below asserts every stream is consumed exactly, so a format change fails loudly.
needs: pip lz4 (zstandard only if a file uses zstd).
usage: python gen_kit_colors.py [game_csgo_dir]
"""
import os, re, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gen_kit_owners import CSGO, vpk_tree

import lz4.block

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "kit_colors.inc")


def vpk_file(dirpath, files, name):
    arch, off, ln, pre_at, pre = files[name]
    with open(dirpath, "rb") as f:
        f.seek(pre_at)
        data = f.read(pre)
    if ln:
        with open(dirpath.replace("_dir.vpk", "_%03d.vpk" % arch), "rb") as f:
            f.seek(off)
            data += f.read(ln)
    return data


def resource_block(d, tag):
    _, _, _, boff, bcnt = struct.unpack_from("<IHHII", d, 0)
    base = 8 + boff
    for i in range(bcnt):
        p = base + i * 12
        if d[p:p + 4] == tag:
            off, sz = struct.unpack_from("<II", d, p + 4)
            return d[p + 4 + off:p + 4 + off + sz]
    return None


class Buf:
    def __init__(s, raw, nbytes, nints, ndbl, nobj=0):
        s.counts = struct.unpack_from("<%dI" % nobj, raw, 0)
        p = 4 * nobj
        s.bytes = raw[p:p + nbytes]
        p = (p + nbytes + 3) // 4 * 4
        s.ints = struct.unpack_from("<%di" % nints, raw, p)
        p += 4 * nints
        if ndbl:
            p = (p + 7) // 8 * 8
        s.dbl = struct.unpack_from("<%dd" % ndbl, raw, p)
        s.end = p + 8 * ndbl
        s.b = s.i = s.d = s.o = 0

    def B(s):
        s.b += 1
        return s.bytes[s.b - 1]

    def I(s):
        s.i += 1
        return s.ints[s.i - 1]

    def D(s):
        s.d += 1
        return s.dbl[s.d - 1]


def kv3_decode(blk):
    if blk[:4] != b"\x053VK":
        raise ValueError("kv3 magic %r" % blk[:4])
    f = struct.unpack_from("<IHHIIIIHHIIIIIIIIIIIIIIIIII", blk, 20)
    comp, nb1, ni1, nd1, ntypes = f[0], f[3], f[4], f[5], f[6]
    u1, c1, u2, c2, nb2, ni2, nd2, nobj = f[15], f[16], f[17], f[18], f[19], f[21], f[22], f[24]
    p = 120
    if comp == 0:
        r1, r2 = blk[p:p + u1], blk[p + u1:p + u1 + u2]
    elif comp == 1:
        r1 = lz4.block.decompress(blk[p:p + c1], uncompressed_size=u1)
        r2 = lz4.block.decompress(blk[p + c1:p + c1 + c2], uncompressed_size=u2)
    elif comp == 2:
        import zstandard
        d = zstandard.ZstdDecompressor()
        r1 = d.decompress(blk[p:p + c1], max_output_size=u1)
        r2 = d.decompress(blk[p + c1:p + c1 + c2], max_output_size=u2)
    else:
        raise ValueError("kv3 compression %d" % comp)

    b1, b2 = Buf(r1, nb1, ni1, nd1), Buf(r2, nb2, ni2, nd2, nobj)
    strs = b1.bytes.split(b"\0")[:b1.I()]
    types = r2[b2.end:b2.end + ntypes]
    tp = [0]

    def T():
        t = types[tp[0]]
        tp[0] += 1
        if t & 0x80:
            tp[0] += 1
            t &= 0x7F
        return t

    def S(b):
        v = b.I()
        return None if v < 0 else strs[v].decode("utf-8", "replace")

    consts = {1: None, 13: True, 14: False, 15: 0, 16: 1, 17: 0.0, 18: 1.0}

    def val(t, b):
        if t in consts:
            return consts[t]
        if t == 5:
            return b.D()
        if t == 6:
            return S(b)
        if t == 7:
            return b"<blob>"
        if t in (11, 12):
            return b.I()
        if t == 9:
            n = b2.counts[b2.o]
            b2.o += 1
            return {S(b2): val(T(), b) for _ in range(n)}
        if t == 8:
            return [val(T(), b) for _ in range(b.I())]
        if t in (0x18, 0x19):
            n, sub = b.B(), T()
            return [val(sub, b1 if t == 0x19 else b) for _ in range(n)]
        raise ValueError("kv3 type %d" % t)

    root = val(T(), b2)
    if (b1.d, b2.d, tp[0], b2.o, b2.i) != (len(b1.dbl), len(b2.dbl), len(types), len(b2.counts), len(b2.ints)):
        raise ValueError("kv3 streams not fully consumed")
    return root


def walk(node):
    if isinstance(node, dict):
        yield node
        for v in node.values():
            yield from walk(v)
    elif isinstance(node, list):
        for v in node:
            yield from walk(v)


def paint_vmat(compmat):
    specific = [n for n in walk(compmat) if n.get("m_nCompositeMaterialInputContainerSourceType") == "CONTAINER_SOURCE_TYPE_SPECIFIC_MATERIAL"]
    for n in specific:
        if n.get("m_strAlias") == "paint":
            return n.get("m_strSpecificContainerMaterial")
    return specific[0].get("m_strSpecificContainerMaterial") if len(specific) == 1 else None


def main():
    csgo = sys.argv[1] if len(sys.argv) > 1 else CSGO
    dirpath = os.path.join(csgo, "pak01_dir.vpk")
    files = {k.lower(): v for k, v in vpk_tree(dirpath).items()}
    items = vpk_file(dirpath, files, "scripts/items/items_game.txt").decode("utf-8", "replace").replace("\r", "")

    kits = {}
    for sec in re.finditer(r'\n\t"paint_kits"\n\t\{(.*?)\n\t\}', items, re.S):
        for kid, body in re.findall(r'\n\t\t"(\d+)"\n\t\t\{(.*?)\n\t\t\}', sec.group(1), re.S):
            name = re.search(r'"name"\s+"([^"]+)"', body)
            path = re.search(r'"composite_material_path"\s+"([^"]+)"', body)
            if name:
                kits.setdefault(int(kid), (name.group(1).lower(), path.group(1).lower() if path else None))

    old_kv3 = []

    def load(path):
        key = path.replace("\\", "/").lower() + "_c"
        if key not in files:
            return None
        blk = resource_block(vpk_file(dirpath, files, key), b"DATA")
        if blk and blk[:4] != b"\x053VK":
            old_kv3.append(key)
            return None
        return kv3_decode(blk) if blk else None

    rows, no_vmat, no_color = [], 0, 0
    for kid, (name, path) in sorted(kits.items()):
        if kid <= 0 or kid >= 10000:
            continue
        compmat = load(path or "weapons/paints/legacy/%s.vcompmat" % name)
        vmat_path = paint_vmat(compmat) if compmat else None
        vmat = load(vmat_path) if vmat_path else None
        if not vmat:
            no_vmat += 1
            continue
        vectors = {p.get("m_name"): p.get("m_value") for p in vmat.get("m_vectorParams") or []}
        colors = [vectors.get("g_vColor%d" % i) for i in range(4)]
        if not all(c and len(c) >= 3 for c in colors):
            no_color += 1
            continue
        rows.append((kid, [min(255, max(0, int(round(c[j] * 255.0)))) for c in colors for j in range(3)]))

    assert len(rows) > 900, "too few kits with colors: %d" % len(rows)
    with open(OUT, "w", newline="\n") as f:
        f.write("// GENERATED by gen_kit_colors.py - paint kit id, g_vColor0..3 rgb ( paint vmat of the kit's vcompmat )\n")
        for kid, c in rows:
            f.write("{ %d, { %s } },\n" % (kid, ", ".join(str(v) for v in c)))
    print("kit_colors.inc: %d rows, %d kits without paint vmat, %d without g_vColor0..3, %d skipped kv3 v3/v4 files %s" %
          (len(rows), no_vmat, no_color, len(old_kv3), old_kv3[:5]))


if __name__ == "__main__":
    main()
