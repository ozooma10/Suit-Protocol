"""Build a local AstroNAV VisorHUD 1.3 override from the installed menus with FFDec 26."""
import argparse
from pathlib import Path
import struct
import subprocess
import tempfile
import xml.etree.ElementTree as ET
import zlib


def require(condition, message):
    if not condition:
        raise ValueError(message)


def abc_tag(movie):
    """Locate the sole DoABC2. Keep every original graphics tag, including GFX extensions."""
    data = zlib.decompress(movie[8:]) if movie[:3] == b"CWS" else movie[8:]
    require(movie[:3] in (b"GFX", b"FWS", b"CWS") and len(data) + 8 == struct.unpack_from("<I", movie, 4)[0],
            "Unsupported or truncated menu")
    pos = (5 + 4 * (data[0] >> 3) + 7) // 8 + 4  # RECT, frame rate, frame count
    blocks = []
    while pos < len(data):
        header, = struct.unpack_from("<H", data, pos)
        pos += 2
        size = header & 63
        if size == 63:
            size, = struct.unpack_from("<I", data, pos)
            pos += 4
        if header >> 6 == 82:
            require((header & 63) == 63, "Expected a long DoABC2 tag")
            blocks.append((data[:pos-4], data[pos:pos+size], data[pos+size:]))
        pos += size
    require(len(blocks) == 1 and pos == len(data), "Expected exactly one script block")
    return blocks[0]


def u30(value):
    return bytes([value]) if value < 128 else bytes([128 | (value & 127)]) + u30(value >> 7)


def branch(op, body):
    return bytes([op]) + len(body).to_bytes(3, "little") + body


def patch_abc(tree, scanner):
    """Edit method bodies only at checked AVM2 instruction boundaries in the 1.3 scripts."""
    abc = tree.find(".//abc")
    pool = abc.find("constants")
    strings = pool.find("constant_string")
    names = pool.find("constant_multiname")
    methods = abc.find("method_info")
    bodies = abc.find("bodies")
    code = {int(b.get("method_info")): b for b in bodies}

    def name(item):
        return strings[int(names[int(item.get("name_index"))].get("name_index", 0))].text

    def public(label):
        matches = [i for i, n in enumerate(names) if n.get("kind") == "7" and
                   n.get("namespace_index") == "1" and strings[int(n.get("name_index"))].text == label]
        if matches:
            return matches[0]
        ET.SubElement(strings, "item").text = label
        ET.SubElement(names, "item", type="Multiname", kind="7", name_index=str(len(strings)-1),
                      namespace_index="1", namespace_set_index="0", qname_index="0")
        return len(names)-1

    def traits(label):
        cls, = [c for c in abc.find("instance_info") if name(c) == label]
        return cls.find("instance_traits/traits")

    menu = traits("MonocleMenu" if scanner else "HUDMenu")
    visor = traits("MonocleStyle" if scanner else "VisorManager")
    members = {name(t): t for t in visor}
    require(not any(name(t) == "OnSuitProtocolHelmetState" for t in menu), "Menu already has a callback")
    require(pool.find("constant_namespace")[1].get("kind") == "22" and
            not strings[int(pool.find("constant_namespace")[1].get("name_index"))].text,
            "Expected an empty public package")

    def member(label):
        return u30(int(members[label].get("name_index")))

    def slot(owner, label):
        idx = public(label)
        item = ET.SubElement(owner, "item", type="TraitSlotConst", kindType="0", kindFlags="0",
                             name_index=str(idx), slot_id="0", type_index=str(public("Boolean")),
                             value_index="0", value_kind="0", deleted="false")
        ET.SubElement(item, "metadata")
        return u30(idx)

    def method(owner, label, argc, instructions):
        index = str(len(methods))
        depth = next(int(code[int(t.get("method_info"))].get("init_scope_depth"))
                     for t in owner if t.get("kindType") == "1")
        info = ET.SubElement(methods, "item", type="MethodInfo", flags="0",
                             name_index="0", ret_type=str(public("void")))
        params = ET.SubElement(info, "param_types")
        for _ in range(argc):
            ET.SubElement(params, "item").text = str(public("Boolean"))
        ET.SubElement(info, "optional")
        param_names = ET.SubElement(info, "paramNames")
        for _ in range(argc):
            ET.SubElement(param_names, "item").text = "0"
        item = ET.SubElement(owner, "item", type="TraitMethodGetterSetter", kindType="1", kindFlags="0",
                             name_index=str(public(label)), disp_id="0", method_info=index, deleted="false")
        ET.SubElement(item, "metadata")
        body = ET.SubElement(bodies, "item", type="MethodBody", method_info=index,
                             codeBytes=(b"\xd0\x30" + instructions + b"\x47").hex(),
                             init_scope_depth=str(depth), max_scope_depth=str(depth+1), max_regs="4", max_stack="4")
        ET.SubElement(body, "exceptions")
        ET.SubElement(ET.SubElement(body, "traits", type="Traits"), "traits")
        return u30(public(label))

    def body(label):
        result = code[int(members[label].get("method_info"))]
        require(not len(result.find("exceptions")), f"Unexpected exception table in {label}")
        return result

    # Boolean slots default to false, so a missing plugin leaves power detection intact.
    off = slot(menu, "suitProtocolVisorOff")
    power = slot(visor, "suitProtocolPowerOff")
    # this.suitProtocolVisorOff = !(equipped & sealed)
    method(menu, "OnSuitProtocolHelmetState", 2, b"\xd0\xd1\xd2\xa8\x96\x61" + off)
    env = body("onEnvData" if scanner else "onEnvironmentEffectsData")
    original = bytes.fromhex(env.get("codeBytes"))
    seen, hidden = member("envSeen"), member("noHelmet")
    # Reuse AstroNAV's original boot, shutdown and refresh block, including its
    # relative branches. Preserve local 3 (previous helmet state) and, on the
    # scanner, local 2 (whether an environment sample was already seen).
    if scanner:
        host = u30(public("parent"))
        sample = b"\x62\x04"  # getlocal 4 (soakNow)
        start = b"\xd0\x26\x61" + seen + b"\xd0"
        end = b"\xd0\x4f" + member("tryForceClose") + b"\x00\x47"
        mark_seen = b"\xd0\x26\x61" + seen
    else:
        host = member("host")
        sample = b"\x60" + member("soak")
        start = b"\x5e" + hidden
        end = b"\x60" + member("topRight") + sample
        mark_seen = b""
    detect = start + sample + b"\x24\x00\xae\x61" + hidden
    require(original.count(detect) == 1 and original.count(end) == 1, "Unknown helmet detection code")
    before, tail = original.split(detect)
    transition, after = tail.split(end)
    expected = (194, 0x4f, 0xbc) if scanner else (635, 0xb3, 0x14a)
    require((len(original), len(before), len(original)-len(after)-len(end)) == expected,
            "Unexpected AstroNAV environment method layout")

    # Preserve AstroNAV's power check even when a helmet is sealed. Only
    # consult the callback on an attached HUDMenu or MonocleMenu instance.
    force_off = b"\xd0\x26\x61" + hidden
    read_off = b"\xd1\x66" + off + branch(0x12, force_off)
    apply = (
        b"\xd0\x66" + seen + b"\xd6\xd0\x66" + hidden + b"\xd7" + mark_seen +
        b"\xd0\xd0\x66" + power + b"\x61" + hidden +
        b"\xd0\x66" + host + b"\xd5\xd1" + branch(0x12, read_off) + transition
    )
    update = method(visor, "suitProtocolRefreshHelmet", 0, apply)
    call = b"\xd0\x4f" + update + b"\x00"
    env.set("codeBytes", (before + b"\xd0" + sample + b"\x24\x00\xae\x61" + power + call + end + after).hex())

    # Cosmetic stows produce no EnvironmentEffectsData event. Check the cached
    # power and the latest callback on frame updates after the first sample.
    frame = body("onFrame")
    old = bytes.fromhex(frame.get("codeBytes"))
    require(old.startswith(b"\xd0\x30"), "Unexpected frame prologue")
    frame.set("codeBytes", (old[:2] + b"\xd0\x66" + seen + branch(0x12, call) + old[2:]).hex())


def build(ffdec, source, output):
    require(not output.exists(), f"Choose a new output folder, {output} already exists")
    results = {}
    with tempfile.TemporaryDirectory() as temp:
        for base in ("hudmenu.gfx", "monoclemenu.swf"):
            xml = Path(temp) / (base + ".xml")
            path = source / base
            large = path.with_stem(path.stem + "_lrg")
            original = path.read_bytes()
            require(large.read_bytes() == original, f"Unexpected large-font variant of {base}")
            prefix, _, suffix = abc_tag(original)
            subprocess.run([ffdec, "-swf2xml", path, xml], check=True)
            tree = ET.parse(xml)
            patch_abc(tree, base.startswith("monocle"))
            tree.write(xml, encoding="utf-8", xml_declaration=True)
            patched = Path(temp) / base
            subprocess.run([ffdec, "-xml2swf", xml, patched], check=True)
            _, script, _ = abc_tag(patched.read_bytes())
            require(b"OnSuitProtocolHelmetState" in script, "Callback missing from patched movie")
            payload = prefix + struct.pack("<I", len(script)) + script + suffix
            header = original[:4] + struct.pack("<I", len(payload)+8)
            movie = header + (zlib.compress(payload) if original[:3] == b"CWS" else payload)
            patched.write_bytes(movie)
            check = Path(temp) / (base + ".check.xml")
            subprocess.run([ffdec, "-swf2xml", patched, check], check=True)
            exported = ET.parse(check)
            require([b.attrib for b in tree.find(".//abc/bodies")] ==
                    [b.attrib for b in exported.find(".//abc/bodies")],
                    f"FFDec changed the script bodies in {base}")
            results[path.name] = results[large.name] = movie
    interface = output / "Interface"
    interface.mkdir(parents=True)
    for filename, movie in results.items():
        (interface / filename).write_bytes(movie)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="Original AstroNAV Interface folder")
    parser.add_argument("output", type=Path, help="New mod folder")
    parser.add_argument("--ffdec", default=r"C:\Program Files (x86)\FFDec\ffdec-cli.exe")
    args = parser.parse_args()
    build(args.ffdec, args.source, args.output)
