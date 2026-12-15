#!/usr/bin/env python3
"""Recorta/centraliza animações já importadas de 128x32 para 68x68 (área do widget periférico).

Para cada zmkx/oled_anims/<id>/<id>.c|.h existente com 128x32:
  - decodifica cada frame (LVGL 1 bpp, MSB primeiro, bit 1 = apagado, bit 0 = aceso);
  - recorta as 68 colunas centrais (x = 30..97) do frame 128x32;
  - põe essa faixa de 32 linhas no meio vertical de um frame 68x68 (y = 18..49);
    o resto fica apagado (bit 1, o mesmo "fundo" de oled-anim.py). Pixels mantêm tamanho;
  - reescreve <id>.c e <id>.h com o mesmo formato e símbolos (via oled-anim.py),
    com ZMKX_OLED_<ID>_W/H = 68;
  - regenera preview.gif/preview.png em cada diretório de --assets (omissão: o padrão
    do oled-anim.py) e atualiza width/height para 68 em index.json (só esses campos).

Idempotente: animações que já estão em 68x68 são puladas.
Só stdlib. Reutiliza os codificadores de scripts/oled-anim.py (carregado por caminho).

Uso:
  oled-resize.py [--assets DIR ...] [id ...]
Sem ids, processa todas as animações 128x32 de zmkx/oled_anims/.
Saída: uma linha JSON por animação, ou {"ok": false, "error": ...} em caso de erro.
"""

import argparse
import importlib.util
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
OUT_C_DIR = os.path.join(ROOT, "zmkx", "oled_anims")

OLD_W, OLD_H = 128, 32
NEW_W, NEW_H = 68, 68
SRC_X = (OLD_W - NEW_W) // 2   # 30: primeira coluna da faixa central
DST_Y = (NEW_H - OLD_H) // 2   # 18: primeira linha da faixa no quadro 68x68
PREVIEW_SCALE = 3


def _load_anim_module():
    path = os.path.join(HERE, "oled-anim.py")
    spec = importlib.util.spec_from_file_location("oled_anim", path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    if (mod.DISP_W, mod.DISP_H) != (NEW_W, NEW_H):
        raise RuntimeError(f"oled-anim.py deveria estar em {NEW_W}x{NEW_H}, está em "
                           f"{mod.DISP_W}x{mod.DISP_H}")
    return mod


oa = _load_anim_module()


def parse_h(path, up):
    with open(path, encoding="utf-8") as f:
        s = f.read()

    def num(name):
        m = re.search(rf"#define {up}_{name} (\d+)", s)
        if not m:
            raise ValueError(f"{path}: falta {up}_{name}")
        return int(m.group(1))

    return {"frames": num("FRAMES"), "fps": num("FPS"), "w": num("W"), "h": num("H")}


def parse_c_frames(path, aid, n, w, h):
    """Devolve a lista de bitmaps (bytes) de cada frame, sem a paleta."""
    with open(path, encoding="utf-8") as f:
        s = f.read()
    row = (w + 7) // 8
    want = row * h
    sym = f"zmkx_oled_{aid}"
    frames = []
    for i in range(n):
        m = re.search(rf"const LV_ATTRIBUTE_MEM_ALIGN uint8_t {sym}_{i:02d}_map\[\] = \{{(.*?)\n\}};",
                      s, re.S)
        if not m:
            raise ValueError(f"{path}: frame {i:02d} não encontrado")
        body = re.sub(r"ZMKX_OLED_PAL,?", "", m.group(1))
        data = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", body))
        if len(data) != want:
            raise ValueError(f"{path}: frame {i:02d} tem {len(data)} bytes, esperado {want}")
        frames.append(data)
    return frames


def decode_lit(data, w, h):
    """1 = aceso. Bit 0 = aceso; bit 1 = apagado (MSB primeiro, linhas de ceil(w/8) bytes)."""
    row = (w + 7) // 8
    lit = bytearray(w * h)
    for y in range(h):
        for x in range(w):
            bit = (data[y * row + x // 8] >> (7 - x % 8)) & 1
            lit[y * w + x] = 0 if bit else 1
    return lit


def crop_center(lit):
    out = bytearray(NEW_W * NEW_H)
    for y in range(OLD_H):
        for x in range(NEW_W):
            out[(DST_Y + y) * NEW_W + x] = lit[y * OLD_W + SRC_X + x]
    return out


def write_preview(assets, aid, lits, fps):
    prev_dir = os.path.join(assets, aid)
    os.makedirs(prev_dir, exist_ok=True)
    W, H = NEW_W * PREVIEW_SCALE, NEW_H * PREVIEW_SCALE
    scaled = [oa.scale_nn(m, NEW_W, NEW_H, PREVIEW_SCALE) for m in lits]
    oa.gif_write(os.path.join(prev_dir, "preview.gif"), W, H, scaled,
                 [(16, 16, 16), (255, 255, 255)], max(1, round(100 / fps)))
    first = bytes(255 if v else 16 for v in scaled[0])
    oa.png_write_gray(os.path.join(prev_dir, "preview.png"), W, H, first)


def update_index(index_path, aid):
    with open(index_path, encoding="utf-8") as f:
        data = json.load(f)
    hit = False
    for entry in data.get("animations", []):
        if entry.get("id") == aid:
            entry["width"] = NEW_W
            entry["height"] = NEW_H
            hit = True
    if not hit:
        raise ValueError(f"{index_path}: sem entrada para {aid}")
    tmp = index_path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(data, f, ensure_ascii=False, indent=2)
        f.write("\n")
    os.replace(tmp, index_path)


def resize_one(aid, assets_dirs):
    base = os.path.join(OUT_C_DIR, aid)
    c_path = os.path.join(base, f"{aid}.c")
    h_path = os.path.join(base, f"{aid}.h")
    up = f"ZMKX_OLED_{aid.upper()}"
    meta = parse_h(h_path, up)
    if (meta["w"], meta["h"]) == (NEW_W, NEW_H):
        return {"id": aid, "skipped": True, "reason": "já 68x68"}
    if (meta["w"], meta["h"]) != (OLD_W, OLD_H):
        raise ValueError(f"{aid}: tamanho {meta['w']}x{meta['h']}, esperado 128x32")

    frames_in = parse_c_frames(c_path, aid, meta["frames"], OLD_W, OLD_H)
    lits, frames_out = [], []
    for data in frames_in:
        lit = crop_center(decode_lit(data, OLD_W, OLD_H))
        lits.append(lit)
        frames_out.append(oa.pack_frame_c_bytes(lit))

    # Escreve o .c/.h com o mesmo formato do importador (DISP_W/H já 68).
    with open(c_path, "w", encoding="utf-8") as f:
        f.write(oa.c_source(aid, frames_out))
    with open(h_path, "w", encoding="utf-8") as f:
        f.write(oa.h_source(aid, meta["frames"], meta["fps"]))

    for assets in assets_dirs:
        write_preview(assets, aid, lits, meta["fps"])
        update_index(os.path.join(assets, "index.json"), aid)

    return {"id": aid, "frames": meta["frames"], "fps": meta["fps"],
            "from": f"{OLD_W}x{OLD_H}", "to": f"{NEW_W}x{NEW_H}",
            "assets": assets_dirs}


def all_ids():
    out = []
    for name in sorted(os.listdir(OUT_C_DIR)):
        h_path = os.path.join(OUT_C_DIR, name, f"{name}.h")
        if os.path.isfile(h_path):
            out.append(name)
    return out


def main(argv=None):
    p = argparse.ArgumentParser(description="Recorta animações 128x32 para 68x68 (ver docstring).")
    p.add_argument("ids", nargs="*", help="ids (omissão: todas em zmkx/oled_anims)")
    p.add_argument("--assets", action="append", metavar="DIR",
                   help="diretório de assets (prévia + index.json); pode repetir-se. "
                        "Omissão: o padrão do oled-anim.py")
    args = p.parse_args(argv)
    assets_dirs = []
    for d in args.assets or [oa.ASSETS_OLED]:
        real = os.path.realpath(os.path.expanduser(d))
        if real not in assets_dirs:
            assets_dirs.append(real)

    ids = args.ids or all_ids()
    rc = 0
    for aid in ids:
        try:
            print(json.dumps(resize_one(aid, assets_dirs), ensure_ascii=False))
        except Exception as e:  # noqa: BLE001
            rc = 1
            print(json.dumps({"ok": False, "id": aid, "error": str(e)}, ensure_ascii=False))
    return rc


if __name__ == "__main__":
    sys.exit(main())
