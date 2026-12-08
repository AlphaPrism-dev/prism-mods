#!/usr/bin/env python3
"""Generate recipe_lab_data.h directly from voxivoid/recipe-lab-sony-pmca Recipes.java (1:1 port)."""
import pathlib
import re

RECIPES_JAVA = pathlib.Path(
    __import__("os").environ.get("RECIPE_LAB_SRC", "../recipe-lab-sony-pmca"), "src/com/voxivoid/recipelab/Recipes.java"
)
OUT_H = pathlib.Path(
    __file__).parent / ("recipe_lab_data.h"
)

GROUPS = [
    ("SONY", "Sony"),
    ("FSIM", "Fuji Sim"),
    ("FFILM", "Fuji Film"),
    ("KODAK", "Kodak"),
    ("CINE", "Cine"),
    ("RICOH", "Ricoh GR"),
    ("LEICA", "Leica"),
    ("HASSEL", "Hasselblad"),
    ("CANIK", "Canon/Nikon"),
    ("PANOLY", "Pana/Oly"),
    ("OTHER", "Other"),
    ("ILFORD", "Ilford"),
]
GROUP_IDX = {k: i for i, (k, _) in enumerate(GROUPS)}

STYLES = {
    "STD": 1, "VIVID": 2, "NEUTRAL": 3, "PORTRAIT": 4, "LANDSCAPE": 5,
    "MONO": 6, "CLEAR": 7, "DEEP": 8, "LIGHT": 9, "SUNSET": 10,
    "NIGHT": 11, "AUTUMN": 12, "SEPIA": 14,
}
CONSTS = {
    "AUTO": 1, "K": 14,
    "DRO_OFF": 0, "DRO_AUTO": 6,
    "PE_OFF": 0, "PE_TOY": 1, "PE_POP": 2, "PE_RETRO": 4, "PE_HIGHKEY": 5, "PE_HCMONO": 7,
}

def eval_tok(tok):
    tok = tok.strip()
    if tok in STYLES:
        return STYLES[tok]
    if tok in CONSTS:
        return CONSTS[tok]
    return int(tok)

src = RECIPES_JAVA.read_text(encoding="utf-8")
rx = re.compile(r'new\s+Recipe\(\s*([A-Z]+)\s*,\s*"([^"]+)"\s*,([^)]+)\)')
recipes = []
for m in rx.finditer(src):
    grp_tok, name, rest = m.group(1), m.group(2), m.group(3)
    if grp_tok not in GROUP_IDX:
        continue
    args = [eval_tok(x) for x in rest.split(",")]
    # Pad optional args to match Recipes.java constructors:
    # (style, sat, con, sharp, wbMode, kelvin, ab, gm [, pe=0, ev=0, dro=DRO_AUTO [, sub=0]])
    while len(args) < 8:
        args.append(0)
    if len(args) == 8:
        args += [0, 0, 6, 0]
    elif len(args) == 11:
        args += [0]
    style, sat, con, sharp, wb_mode, kelvin, ab, gm, pe, ev, dro, sub = args[:12]
    recipes.append((GROUP_IDX[grp_tok], name, style, sat, con, sharp, wb_mode, kelvin, ab, gm, pe, ev, dro, sub))

assert len(recipes) == 77, f"Expected 77 recipes (FACTORY + 76), got {len(recipes)}"

group_start = [-1] * len(GROUPS)
for idx, r in enumerate(recipes):
    if group_start[r[0]] < 0:
        group_start[r[0]] = idx

lines = [
    "/* Auto-generated 1:1 port of voxivoid/recipe-lab-sony-pmca Recipes.java (76 recipes). */",
    "#ifndef RECIPE_LAB_DATA_H",
    "#define RECIPE_LAB_DATA_H",
    "#include <stdint.h>",
    "",
    f"#define RL_NUM_GROUPS  {len(GROUPS)}u",
    f"#define RL_NUM_RECIPES {len(recipes)}u",
    "",
    "typedef struct {",
    "    uint8_t  group;",
    "    uint8_t  style;      /* 1..12, 14 */",
    "    int8_t   sat;        /* -3..+3 */",
    "    int8_t   con;        /* -3..+3 */",
    "    int8_t   sharp;      /* -3..+3 */",
    "    uint8_t  wb_mode;    /* 0=keep, 1=AWB, 14=Kelvin */",
    "    uint8_t  kelvin100;  /* kelvin / 100 (25..99), or 0 */",
    "    int8_t   ab;         /* -7..+7 (amber +) */",
    "    int8_t   gm;         /* -7..+7 (green + in Recipes.java; negated for Sony API) */",
    "    uint8_t  pe;         /* 0=off, 1..13 Picture Effect */",
    "    int8_t   ev;         /* 1/3 EV steps */",
    "    uint8_t  dro;        /* 0=off, 1..5=Lv1..5, 6=Auto */",
    "    char     name[36];",
    "} RecipeEntry;",
    "",
    "static const char RL_GROUP_NAMES[RL_NUM_GROUPS][12] = {",
]
for _, label in GROUPS:
    lines.append(f'    "{label}",')
lines.append("};")
lines.append("")
lines.append("static const uint8_t RL_GROUP_START[RL_NUM_GROUPS] = {")
lines.append("    " + ", ".join(str(x) for x in group_start))
lines.append("};")
lines.append("")
lines.append("static const RecipeEntry RL_RECIPES[RL_NUM_RECIPES] = {")
for grp, name, style, sat, con, sharp, wb_mode, kelvin, ab, gm, pe, ev, dro, sub in recipes:
    k100 = kelvin // 100 if wb_mode == 14 and kelvin >= 2500 else 0
    short_name = name[:35]
    lines.append(
        f'    {{ {grp:2d}u, {style:2d}u, {sat:2d}, {con:2d}, {sharp:2d}, '
        f'{wb_mode:2d}u, {k100:2d}u, {ab:2d}, {gm:2d}, {pe:2d}u, {ev:2d}, {dro:2d}u, "{short_name}" }},'
    )
lines.append("};")
lines.append("")
lines.append("#endif /* RECIPE_LAB_DATA_H */")
lines.append("")

OUT_H.parent.mkdir(parents=True, exist_ok=True)
OUT_H.write_text("\n".join(lines), encoding="utf-8")
print(f"Wrote {OUT_H} ({len(recipes)} recipes, {len(GROUPS)} groups)")
