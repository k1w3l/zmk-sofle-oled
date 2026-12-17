#!/usr/bin/env python3
"""Gira 90 graus para a direita (horário) os frames 68x68 de animações já importadas.

As animações 68x68 geradas por oled-resize.py têm a arte numa faixa paisagem 68x32
(linhas 18..49). O widget do nice_oled desenha num canvas retrato que é rotacionado
para o painel 128x32, então esses frames precisam ficar na orientação das originais.
Para cada zmkx/oled_anims/<id>/<id>.h 68x68:
  - decodifica cada frame (LVGL 1 bpp, MSB primeiro, bit 1 = apagado, bit 0 = aceso);
  - rotaciona: pixel (x, y) -> (67 - y, x)  (horário); a faixa 68x32 vira 32x68 centrada;
  - reescreve <id>.c e <id>.h com o mesmo formato (via oled-anim.py), acrescentando
    #define ZMKX_OLED_<ID>_ROT90 1 no .h;
  - refaz preview.gif/preview.png em cada diretório de --assets (omissão: o padrão do
    oled-anim.py). index.json não muda: largura e altura continuam 68x68.

Idempotente: se o .h já tiver ZMKX_OLED_<ID>_ROT90 1, a animação é pulada (não gira duas vezes).
Só stdlib. Reutiliza a decodificação de oled-resize.py e os codificadores de oled-anim.py.

Uso:
  oled-rotate.py [--assets DIR ...] [id ...]
Sem ids, processa todas as animações em zmkx/oled_anims/.
Saída: uma linha JSON por animação, ou {"ok": false, "error": ...} em caso de erro.
"""

import argparse
import importlib.util
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def _load(name, fname):
    spec = importlib.util.spec_from_file_location(name, os.path.join(HERE, fname))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


oa = _load("oled_anim", "oled-anim.py")
rs = _load("oled_resize", "oled-resize.py")

DISP_W, DISP_H = oa.DISP_W, oa.DISP_H
OUT_C_DIR = oa.OUT_C_DIR


def rotate_one(aid, assets_dirs):
    base = os.path.join(OUT_C_DIR, aid)
    c_path = os.path.join(base, f"{aid}.c")
    h_path = os.path.join(base, f"{aid}.h")
    up = f"ZMKX_OLED_{aid.upper()}"

    with open(h_path, encoding="utf-8") as f:
        h_text = f.read()
    if f"#define {up}_ROT90 1" in h_text:
        return {"id": aid, "skipped": True, "reason": "já girado (ROT90)"}

    meta = rs.parse_h(h_path, up)
    if (meta["w"], meta["h"]) != (DISP_W, DISP_H):
        raise ValueError(f"{aid}: tamanho {meta['w']}x{meta['h']}, esperado {DISP_W}x{DISP_H}")

    frames_in = rs.parse_c_frames(c_path, aid, meta["frames"], DISP_W, DISP_H)
    lits, frames_out = [], []
    for data in frames_in:
        lit = oa.rotate_cw(rs.decode_lit(data, DISP_W, DISP_H))
        lits.append(lit)
        frames_out.append(oa.pack_frame_c_bytes(lit))

    # Tudo calculado antes de escrever: um erro não deixa ficheiros pela metade.
    c_text = oa.c_source(aid, frames_out)
    h_new = oa.h_source(aid, meta["frames"], meta["fps"], rot90=True)
    with open(c_path, "w", encoding="utf-8") as f:
        f.write(c_text)
    with open(h_path, "w", encoding="utf-8") as f:
        f.write(h_new)

    for assets in assets_dirs:
        rs.write_preview(assets, aid, lits, meta["fps"])

    return {"id": aid, "frames": meta["frames"], "fps": meta["fps"],
            "rotated": "90 graus horário", "assets": assets_dirs}


def main(argv=None):
    p = argparse.ArgumentParser(description="Gira 90 graus horário os frames 68x68 (ver docstring).")
    p.add_argument("ids", nargs="*", help="ids (omissão: todas em zmkx/oled_anims)")
    p.add_argument("--assets", action="append", metavar="DIR",
                   help="diretório de assets (prévia); pode repetir-se. "
                        "Omissão: o padrão do oled-anim.py")
    args = p.parse_args(argv)
    assets_dirs = []
    for d in args.assets or [oa.ASSETS_OLED]:
        real = os.path.realpath(os.path.expanduser(d))
        if real not in assets_dirs:
            assets_dirs.append(real)

    ids = args.ids or rs.all_ids()
    rc = 0
    for aid in ids:
        try:
            print(json.dumps(rotate_one(aid, assets_dirs), ensure_ascii=False))
        except Exception as e:  # noqa: BLE001
            rc = 1
            print(json.dumps({"ok": False, "id": aid, "error": str(e)}, ensure_ascii=False))
    return rc


if __name__ == "__main__":
    sys.exit(main())
