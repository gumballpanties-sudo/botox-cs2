"""offline check of the rules skins_lists.cpp applies to the runtime item schema, against the installed build's
items_game.txt + csgo_english.txt (pak01). fails loudly when a cs2 update breaks a rule.
usage: python check_lists.py [game_csgo_dir]
"""
import os, re, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gen_kit_owners import CSGO, vpk_tree, vpk_read

csgo = sys.argv[1] if len(sys.argv) > 1 else CSGO
dirpath = os.path.join(csgo, "pak01_dir.vpk")
files = vpk_tree(dirpath)
items = vpk_read(dirpath, files, "scripts/items/items_game.txt").decode("utf-8", "replace").replace("\r", "")
raw = vpk_read(dirpath, files, "resource/csgo_english.txt")
loc_txt = raw.decode("utf-16-le" if raw[:2] == b"\xff\xfe" else "utf-8", "replace")
loc = {m.group(1).lower(): m.group(2) for m in re.finditer(r'"([^"]+)"\s+"([^"]*)"', loc_txt)}

owners = {}
for line in open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "kit_owners.inc")):
    m = re.match(r'\{ (\d+), "([^"]+)" \},', line)
    if m:
        owners[int(m.group(1))] = m.group(2)

kits = {}
for sec in re.finditer(r'\n\t"paint_kits"\n\t\{(.*?)\n\t\}', items, re.S):
    for kid, body in re.findall(r'\n\t\t"(\d+)"\n\t\t\{(.*?)\n\t\t\}', sec.group(1), re.S):
        g = lambda k: (re.search(r'"%s"\s+"([^"]+)"' % k, body) or [None, ""])[1]
        kits.setdefault(int(kid), (g("name"), g("description_tag"), g("composite_material_path"), g("vmt_path")))

skins, gloves = [], []
for kid, (code, tag, comp, vmt) in kits.items():
    if kid <= 0 or not code or code in ("default", "workshop_default"):
        continue
    display = loc.get((tag or "#PaintKit_%s_Tag" % code).lstrip("#").lower(), code).strip()
    if kid in owners:
        display += " (%s)" % owners[kid]
    is_glove = kid >= 10000 or code.startswith("glove_")
    truth = comp.startswith("gloves/") or "paints_gloves" in vmt
    assert is_glove == truth, "glove rule wrong for kit %d %s" % (kid, code)
    (gloves if is_glove else skins).append((display, kid, code))

for table in (skins, gloves):
    seen = {}
    for d, _, _ in table:
        seen[d] = seen.get(d, 0) + 1
    rows = [d if seen[d] == 1 else "%s [%s]" % (d, c) for d, _, c in table]
    assert len(set(rows)) == len(rows), "duplicate menu row after disambiguation"

here = os.path.dirname(os.path.abspath(__file__))
src = open(os.path.join(here, "skins.cpp"), encoding="utf-8").read()
item_defs = {}
for sec in re.finditer(r'\n\t"items"\n\t\{(.*?)\n\t\}', items, re.S):
    for kid, body in re.findall(r'\n\t\t"(\d+)"\n\t\t\{(.*?)\n\t\t\}', sec.group(1), re.S):
        g = lambda k: (re.search(r'\n\t\t\t"%s"\s+"([^"]+)"' % k, body) or [None, None])[1]
        item_defs.setdefault(int(kid), (g("name") or "", g("model_player")))

# every item that ships a paint kit must be reachable from the menu tables ( chickens excluded )
covered = set()
for block in ("k_weapon_ids[] = {", "k_knives[] = {", "k_gloves[] = {"):
    body = src[src.index(block):]
    body = body[:body.index("};") + 1]
    for d in re.findall(r'(?<![\w.])(\d+)(?=\s*[,}])', body):
        name = item_defs.get(int(d), ("", None))[0]
        name = name[len("weapon_"):] if name.startswith("weapon_") else name
        covered.add(name[:-len("_gloves")] if name.endswith("_gloves") else name)
missing = sorted(set(owners.values()) - covered - {"pet_hen"})
assert not missing, "skinnable items missing from skins.cpp tables: %s" % missing

# every cs2 agent model must have a menu row
agent_rows = set(re.findall(r'"([^"]+\.vmdl)"', open(os.path.join(here, "agent_models.inc")).read()))
agents = sorted(m for n, m in item_defs.values() if n.startswith("customplayer_") and m)
assert not set(agents) - agent_rows, "agents missing: %s" % sorted(set(agents) - agent_rows)

# every agent menu row must have a model the game ships ( row 0 = off )
def inc_rows(path):
    return re.findall(r'^\s*(nullptr|"(?:[^"\\]|\\.)*"),', open(path).read(), re.M)
titles = inc_rows(os.path.join(here, "..", "..", "menu", "agent_names.inc"))
models = inc_rows(os.path.join(here, "agent_models.inc"))
assert len(titles) == len(models), (len(titles), len(models))
shown = [m.strip('"') for t, m in zip(titles[1:], models[1:]) if t != "nullptr"]
for t, m in zip(titles[1:], models[1:]):
    assert (t == "nullptr") == (m == "nullptr"), "agent row name / model mismatch: %s %s" % (t, m)
dead = [m for m in shown if m + "_c" not in files]
assert not dead, "agent models not in pak01: %s" % dead

names = {d for d, _, _ in skins}
assert "Asiimov (awp)" in names and "Dragon Lore (awp)" in names, "owner suffix broken"
assert len(skins) > 1000 and len(gloves) > 80, (len(skins), len(gloves))
print("ok: %d weapon kits, %d glove kits, %d owner rows" % (len(skins), len(gloves), len(owners)))
