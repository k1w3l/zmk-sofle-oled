#!/usr/bin/env python3
"""Importa uma animação (GIF ou diretório de PNG) para o OLED do Sofle.

Converte para o formato que o zmk-nice-oled usa (LVGL 1 bpp, LV_IMG_CF_INDEXED_1BIT),
na área útil do widget periférico de 68x68 px. O painel SSD1306 do Eyelash Sofle é
128x32 (ver boards/shields/eyelash_sofle/eyelash_sofle.dtsi); o widget desenha num
canvas retrato 68x68 que é rotacionado para o painel.

Pipeline (o mesmo recorte que o oled-resize.py fazia, mas já rotacionado):
  1. letterbox da imagem numa faixa paisagem 128x32 (sem cortar);
  2. recorte das 68 colunas centrais (x = 30..97): faixa paisagem 68x32;
  3. faixa no meio vertical de um quadro 68x68 (linhas 18..49), resto apagado;
  4. rotação de 90 graus PARA A DIREITA (horário) do quadro 68x68:
     pixel (x, y) -> (67 - y, x). A faixa 68x32 vira 32x68 centrada na horizontal.
  As animações importadas saem com #define ZMKX_OLED_<ID>_ROT90 1 no .h.
  Animações antigas que ainda não giraram são tratadas por scripts/oled-rotate.py
  (idempotente, via esse mesmo define).

Uso:
  oled-anim.py --input <ficheiro.gif | diretório com .png> --name "<nome>" --fps <n>
               [--max-frames 64] [--dither]

Escreve:
  zmkx/oled_anims/<id>/<id>.c  e  <id>.h   (dentro deste repositório de firmware)
  <DIR>/<id>/preview.gif  (+ preview.png, primeiro frame)
  <DIR>/index.json        (entrada com "custom": true, mode null)
  DIR: cada --assets (repetível); sem a opção, ~/git/zmkx/assets/oled.

NÃO liga a animação ao build: ver scripts/oled_anim_README.md (passo de ligação).
Saída: uma linha JSON, {"ok": true, "id": ...} ou {"ok": false, "error": ...}.
Só stdlib (zlib/struct). Sem Pillow.
"""

import argparse
import json
import os
import re
import struct
import sys
import zlib

DISP_W, DISP_H = 68, 68   # área útil do widget periférico (nice_oled)
MAX_FRAMES_DEFAULT = 64   # 64 x 620 bytes (8 paleta + 9*68 bitmap) = ~39 KB de flash
MAX_FPS = 30
PREVIEW_SCALE = 3

# Faixa paisagem onde a imagem é encaixada antes do recorte (mesmo painel 128x32).
BAND_W, BAND_H = 128, 32
BAND_SRC_X = (BAND_W - DISP_W) // 2   # 30: primeira coluna do centro de 68
BAND_DST_Y = (DISP_H - BAND_H) // 2   # 18: primeira linha da faixa no quadro 68x68

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))  # .../zmk-sofle-oled
OUT_C_DIR = os.path.join(ROOT, "zmkx", "oled_anims")
ASSETS_OLED = "/home/kiwel/git/zmkx/assets/oled"

# Paleta igual à de assets/crystal.c (não invertida): índice 0 = branco (aceso),
# índice 1 = preto. Bit 0 = pixel aceso; bit 1 = apagado.
PAL_NORMAL = "0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0xff"
PAL_INVERTED = "0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff"


# ---------------------------------------------------------------- PNG

def _chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(
        ">I", zlib.crc32(tag + data) & 0xFFFFFFFF)


def png_write_gray(path, w, h, gray):
    raw = bytearray()
    for y in range(h):
        raw.append(0)
        raw += gray[y * w:(y + 1) * w]
    data = (b"\x89PNG\r\n\x1a\n"
            + _chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0))
            + _chunk(b"IDAT", zlib.compress(bytes(raw), 9))
            + _chunk(b"IEND", b""))
    with open(path, "wb") as f:
        f.write(data)


def png_read(path):
    """Devolve (w, h, rgba bytearray). Aceita 8 bits, cores 0/2/3/4/6, sem entrelaçamento."""
    with open(path, "rb") as f:
        d = f.read()
    if d[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"{path}: não é PNG")
    pos = 8
    idat = []
    ihdr = plte = trns = None
    while pos + 8 <= len(d):
        ln = struct.unpack(">I", d[pos:pos + 4])[0]
        tag = d[pos + 4:pos + 8]
        body = d[pos + 8:pos + 8 + ln]
        pos += 12 + ln
        if tag == b"IHDR":
            ihdr = struct.unpack(">IIBBBBB", body)
        elif tag == b"PLTE":
            plte = body
        elif tag == b"tRNS":
            trns = body
        elif tag == b"IDAT":
            idat.append(body)
        elif tag == b"IEND":
            break
    if ihdr is None:
        raise ValueError(f"{path}: PNG sem IHDR")
    w, h, bd, ct, _, _, il = ihdr
    if bd != 8 or ct not in (0, 2, 3, 4, 6) or il != 0:
        raise ValueError(f"{path}: PNG não suportado (bit depth {bd}, cor {ct}, entrelaçado {il})")
    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ct]
    stride = w * channels
    raw = zlib.decompress(b"".join(idat))
    lines = bytearray(h * stride)
    prev = bytearray(stride)
    p = 0
    for y in range(h):
        ft = raw[p]
        line = bytearray(raw[p + 1:p + 1 + stride])
        p += 1 + stride
        for i in range(stride):
            a = line[i - channels] if i >= channels else 0
            b = prev[i]
            c = prev[i - channels] if i >= channels else 0
            if ft == 1:
                line[i] = (line[i] + a) & 0xFF
            elif ft == 2:
                line[i] = (line[i] + b) & 0xFF
            elif ft == 3:
                line[i] = (line[i] + ((a + b) >> 1)) & 0xFF
            elif ft == 4:
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                line[i] = (line[i] + pr) & 0xFF
        lines[y * stride:(y + 1) * stride] = line
        prev = line
    rgba = bytearray(w * h * 4)
    for i in range(w * h):
        s = lines[i * channels:(i + 1) * channels]
        if ct == 0:
            rgb, a = (s[0], s[0], s[0]), 255
        elif ct == 2:
            rgb, a = tuple(s), 255
        elif ct == 4:
            rgb, a = (s[0], s[0], s[0]), s[1]
        elif ct == 6:
            rgb, a = tuple(s[:3]), s[3]
        else:  # paleta
            idx = s[0]
            if plte is None or 3 * idx + 2 >= len(plte):
                raise ValueError(f"{path}: índice de paleta inválido")
            rgb = (plte[3 * idx], plte[3 * idx + 1], plte[3 * idx + 2])
            a = trns[idx] if trns is not None and idx < len(trns) else 255
        rgba[4 * i:4 * i + 4] = bytes((rgb[0], rgb[1], rgb[2], a))
    return w, h, rgba


# ---------------------------------------------------------------- GIF

def _lzw_encode(pixels, min_size):
    clear = 1 << min_size
    eoi = clear + 1
    size = min_size + 1
    codes = [(clear, size)]
    table = {}
    nxt = eoi + 1
    cur = pixels[0]
    for px in pixels[1:]:
        key = (cur, px)
        code = table.get(key)
        if code is not None:
            cur = code
            continue
        codes.append((cur, size))
        table[key] = nxt
        nxt += 1
        if nxt > (1 << size) and size < 12:
            size += 1
        if nxt >= 4000:
            codes.append((clear, size))
            table = {}
            nxt = eoi + 1
            size = min_size + 1
        cur = px
    codes.append((cur, size))
    codes.append((eoi, size))
    out = bytearray()
    acc = 0
    nbits = 0
    for code, sz in codes:
        acc |= code << nbits
        nbits += sz
        while nbits >= 8:
            out.append(acc & 0xFF)
            acc >>= 8
            nbits -= 8
    if nbits:
        out.append(acc & 0xFF)
    return bytes(out)


def gif_write(path, w, h, frames, palette, delay_cs):
    n = len(palette)
    bits = max(1, (n - 1).bit_length())
    min_code = max(2, bits)
    pal = bytearray()
    for r, g, b in palette:
        pal += bytes((r, g, b))
    pal += b"\x00" * (3 * (1 << bits) - len(pal))
    out = bytearray(b"GIF89a")
    out += struct.pack("<HHBBB", w, h, 0x80 | 0x70 | (bits - 1), 0, 0)
    out += pal
    out += b"\x21\xff\x0bNETSCAPE2.0\x03\x01\x00\x00\x00"
    for px in frames:
        out += b"\x21\xf9\x04\x04" + struct.pack("<H", delay_cs) + b"\x00\x00"
        out += b"\x2c" + struct.pack("<HHHHB", 0, 0, w, h, 0)
        out.append(min_code)
        data = _lzw_encode(bytes(px), min_code)
        for i in range(0, len(data), 255):
            chunk = data[i:i + 255]
            out.append(len(chunk))
            out += chunk
        out.append(0)
    out += b"\x3b"
    with open(path, "wb") as f:
        f.write(out)


def _read_sub(d, pos):
    out = bytearray()
    while True:
        n = d[pos]
        pos += 1
        if n == 0:
            break
        out += d[pos:pos + n]
        pos += n
    return bytes(out), pos


def _lzw_decode(data, min_size, npix):
    clear = 1 << min_size
    eoi = clear + 1
    size = min_size + 1
    table = [bytes([i]) for i in range(clear)] + [b"", b""]
    prev = None
    out = bytearray()
    bitpos = 0
    total = len(data) * 8
    while bitpos + size <= total and len(out) < npix:
        bi = bitpos >> 3
        chunk = int.from_bytes(data[bi:bi + 3], "little")
        code = (chunk >> (bitpos & 7)) & ((1 << size) - 1)
        bitpos += size
        if code == clear:
            del table[eoi + 1:]
            size = min_size + 1
            prev = None
            continue
        if code == eoi:
            break
        if prev is None:
            entry = table[code]
        else:
            if code < len(table):
                entry = table[code]
                table.append(prev + entry[:1])
            elif code == len(table):
                entry = prev + prev[:1]
                table.append(entry)
            else:
                raise ValueError("LZW corrompido")
            if len(table) >= (1 << size) and size < 12:
                size += 1
        out += entry
        prev = entry
    return bytes(out[:npix])


def _deinterlace(idx, w, h):
    out = bytearray(w * h)
    src = 0
    for start, step in ((0, 8), (4, 8), (2, 4), (1, 2)):
        for y in range(start, h, step):
            out[y * w:(y + 1) * w] = idx[src * w:(src + 1) * w]
            src += 1
    return out


def gif_read(path):
    """Devolve (w, h, [(rgba_canvas_bytes, delay_cs), ...]) já compostas."""
    with open(path, "rb") as f:
        d = f.read()
    if d[:6] not in (b"GIF87a", b"GIF89a"):
        raise ValueError(f"{path}: não é GIF")
    w, h, packed, _bg, _ar = struct.unpack("<HHBBB", d[6:13])
    pos = 13
    gct = b""
    if packed & 0x80:
        n = 2 << (packed & 7)
        gct = d[pos:pos + 3 * n]
        pos += 3 * n
    canvas = bytearray(w * h * 4)
    frames = []
    gce = None
    while pos < len(d):
        b = d[pos]
        pos += 1
        if b == 0x3B:
            break
        if b == 0x21:
            label = d[pos]
            pos += 1
            sub, pos = _read_sub(d, pos)
            if label == 0xF9 and len(sub) >= 4:
                gce = {"disposal": (sub[0] >> 2) & 7,
                       "delay": struct.unpack("<H", sub[1:3])[0],
                       "tidx": sub[3] if sub[0] & 1 else None}
        elif b == 0x2C:
            ix, iy, iw, ih, ip = struct.unpack("<HHHHB", d[pos:pos + 9])
            pos += 9
            lct = b""
            if ip & 0x80:
                n = 2 << (ip & 7)
                lct = d[pos:pos + 3 * n]
                pos += 3 * n
            min_size = d[pos]
            pos += 1
            data, pos = _read_sub(d, pos)
            idx = _lzw_decode(data, min_size, iw * ih)
            if len(idx) < iw * ih:
                idx = idx + bytes(iw * ih - len(idx))
            if ip & 0x40:
                idx = _deinterlace(idx, iw, ih)
            pal = lct or gct
            disposal = gce["disposal"] if gce else 0
            tidx = gce["tidx"] if gce else None
            delay = gce["delay"] if gce else 0
            gce = None
            saved = bytes(canvas) if disposal == 3 else None
            for y in range(ih):
                cy = iy + y
                if cy >= h:
                    break
                for x in range(iw):
                    cx = ix + x
                    if cx >= w:
                        break
                    v = idx[y * iw + x]
                    if v == tidx or 3 * v + 2 >= len(pal):
                        continue
                    o = (cy * w + cx) * 4
                    canvas[o:o + 4] = bytes((pal[3 * v], pal[3 * v + 1], pal[3 * v + 2], 255))
            frames.append((bytes(canvas), delay))
            if disposal == 2:
                for y in range(min(ih, h - iy)):
                    for x in range(min(iw, w - ix)):
                        o = ((iy + y) * w + ix + x) * 4
                        canvas[o:o + 4] = b"\x00\x00\x00\x00"
            elif disposal == 3 and saved is not None:
                canvas = bytearray(saved)
        else:
            raise ValueError(f"{path}: bloco GIF desconhecido")
    if not frames:
        raise ValueError(f"{path}: GIF sem frames")
    return w, h, frames


# ---------------------------------------------------------------- imagem -> 1 bpp

def fit_gray(rgba, w, h, box_w=DISP_W, box_h=DISP_H):
    """Letterbox box_w x box_h (nearest). Fundo preto. Devolve lista de luminância 0..255."""
    gray = [0.0] * (box_w * box_h)
    scale = min(box_w / w, box_h / h)
    nw = max(1, min(box_w, round(w * scale)))
    nh = max(1, min(box_h, round(h * scale)))
    ox = (box_w - nw) // 2
    oy = (box_h - nh) // 2
    for y in range(nh):
        sy = min(h - 1, (y * h) // nh)
        for x in range(nw):
            sx = min(w - 1, (x * w) // nw)
            o = (sy * w + sx) * 4
            r, g, b, a = rgba[o], rgba[o + 1], rgba[o + 2], rgba[o + 3]
            gray[(oy + y) * box_w + ox + x] = (0.299 * r + 0.587 * g + 0.114 * b) * a / 255.0
    return gray


def to_lit(gray, dither, box_w=DISP_W, box_h=DISP_H):
    """1 = pixel aceso (branco). Limiar 128, ou Floyd-Steinberg com --dither."""
    if not dither:
        return bytearray(1 if v >= 128 else 0 for v in gray)
    g = list(gray)
    lit = bytearray(box_w * box_h)
    for y in range(box_h):
        for x in range(box_w):
            i = y * box_w + x
            old = g[i]
            new = 255.0 if old >= 128 else 0.0
            lit[i] = 1 if new else 0
            err = old - new
            if x + 1 < box_w:
                g[i + 1] += err * 7 / 16
            if y + 1 < box_h:
                if x > 0:
                    g[i + box_w - 1] += err * 3 / 16
                g[i + box_w] += err * 5 / 16
                if x + 1 < box_w:
                    g[i + box_w + 1] += err * 1 / 16
    return lit


def band_lit(rgba, w, h, dither):
    """Imagem de origem -> faixa paisagem 68x32 (letterbox 128x32 e recorte das 68 colunas centrais).

    Mesmo recorte que o oled-resize.py fazia. Devolve 1 = aceso, tamanho DISP_W x BAND_H.
    """
    gray = fit_gray(rgba, w, h, BAND_W, BAND_H)
    cropped = [gray[y * BAND_W + BAND_SRC_X + x] for y in range(BAND_H) for x in range(DISP_W)]
    return to_lit(cropped, dither, DISP_W, BAND_H)


def rotate_cw(lit):
    """Gira um quadro DISP_W x DISP_H 90 graus para a direita (horário): (x, y) -> (DISP_H-1-y, x)."""
    out = bytearray(DISP_W * DISP_H)
    for y in range(DISP_H):
        for x in range(DISP_W):
            out[x * DISP_W + (DISP_H - 1 - y)] = lit[y * DISP_W + x]
    return out


def band_to_frame(band):
    """Faixa 68x32 -> quadro 68x68 centrado verticalmente -> rotacionado 90 graus horário.

    Resultado: a faixa fica 32x68, centrada horizontalmente (é a orientação que o widget usa).
    """
    canvas = bytearray(DISP_W * DISP_H)
    for y in range(BAND_H):
        dst = (BAND_DST_Y + y) * DISP_W
        canvas[dst:dst + DISP_W] = band[y * DISP_W:(y + 1) * DISP_W]
    return rotate_cw(canvas)


def pack_frame_c_bytes(lit):
    """Bitmap LVGL 1 bpp, MSB primeiro. Pixel apagado = bit 1 (índice 1, preto)."""
    row = (DISP_W + 7) // 8
    buf = bytearray(row * DISP_H)
    for y in range(DISP_H):
        for x in range(DISP_W):
            if not lit[y * DISP_W + x]:
                buf[y * row + x // 8] |= 0x80 >> (x % 8)
    return bytes(buf)


def scale_nn(mask, w, h, k):
    out = bytearray(w * k * h * k)
    for y in range(h * k):
        row = mask[(y // k) * w:(y // k + 1) * w]
        out[y * w * k:(y + 1) * w * k] = bytes(v for v in row for _ in range(k))
    return out


# ---------------------------------------------------------------- saída

def c_source(aid, frames_bytes):
    sym = f"zmkx_oled_{aid}"
    lines = [
        f"/* Gerado por scripts/oled-anim.py ({aid}, {len(frames_bytes)} frames). Não editar à mão. */",
        f'#include "{aid}.h"',
        "",
        "#include <lvgl.h>",
        "",
        "#ifndef LV_ATTRIBUTE_MEM_ALIGN",
        "#define LV_ATTRIBUTE_MEM_ALIGN",
        "#endif",
        "",
        "#if CONFIG_NICE_OLED_WIDGET_INVERTED",
        f"#define ZMKX_OLED_PAL {PAL_INVERTED}",
        "#else",
        f"#define ZMKX_OLED_PAL {PAL_NORMAL}",
        "#endif",
        "",
    ]
    for i, fb in enumerate(frames_bytes):
        lines.append(f"const LV_ATTRIBUTE_MEM_ALIGN uint8_t {sym}_{i:02d}_map[] = {{")
        lines.append("    ZMKX_OLED_PAL,")
        for j in range(0, len(fb), 16):
            chunk = ", ".join(f"0x{b:02x}" for b in fb[j:j + 16])
            lines.append(f"    {chunk},")
        lines.append("};")
        lines.append(f"const lv_img_dsc_t {sym}_{i:02d} = {{")
        lines.append("    .header.cf = LV_IMG_CF_INDEXED_1BIT,")
        lines.append("    .header.always_zero = 0,")
        lines.append("    .header.reserved = 0,")
        lines.append(f"    .header.w = {DISP_W},")
        lines.append(f"    .header.h = {DISP_H},")
        lines.append(f"    .data_size = sizeof({sym}_{i:02d}_map),")
        lines.append(f"    .data = {sym}_{i:02d}_map,")
        lines.append("};")
        lines.append("")
    refs = ", ".join(f"&{sym}_{i:02d}" for i in range(len(frames_bytes)))
    lines.append(f"const lv_img_dsc_t *{sym}_imgs[] = {{{refs}}};")
    lines.append("")
    return "\n".join(lines)


def h_source(aid, n, fps, rot90=False):
    """.h da animação. rot90=True marca que os frames já estão girados 90 graus horário."""
    up = f"ZMKX_OLED_{aid.upper()}"
    sym = f"zmkx_oled_{aid}"
    lines = [
        f"/* Gerado por scripts/oled-anim.py ({aid}). Não editar à mão. */",
        "#pragma once",
        "",
        "#include <lvgl.h>",
        "",
        f"#define {up}_FRAMES {n}",
        f"#define {up}_FPS {fps}",
        f"#define {up}_W {DISP_W}",
        f"#define {up}_H {DISP_H}",
    ]
    if rot90:
        lines.append(f"#define {up}_ROT90 1")
    lines += [
        "",
        f"extern const lv_img_dsc_t *{sym}_imgs[];",
        "",
    ]
    return "\n".join(lines)


def update_index(index_path, entry):
    data = {"animations": []}
    if os.path.exists(index_path):
        with open(index_path, encoding="utf-8") as f:
            data = json.load(f)
    anims = [a for a in data.get("animations", []) if a.get("id") != entry["id"]]
    anims.append(entry)
    data["animations"] = anims
    tmp = index_path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(data, f, ensure_ascii=False, indent=2)
        f.write("\n")
    os.replace(tmp, index_path)


def slugify(name):
    s = re.sub(r"[^a-z0-9]+", "_", name.lower()).strip("_")
    if not s:
        raise ValueError("nome sem caracteres válidos (use letras ou dígitos)")
    if s[0].isdigit():
        s = "a_" + s
    return s


def load_frames(path):
    """Devolve [(w, h, rgba)] por ordem de ficheiro (diretório) ou de GIF."""
    if os.path.isdir(path):
        files = sorted(f for f in os.listdir(path) if f.lower().endswith(".png"))
        if not files:
            raise ValueError(f"{path}: sem ficheiros .png")
        return [png_read(os.path.join(path, f)) for f in files]
    low = path.lower()
    if low.endswith(".gif"):
        w, h, frames = gif_read(path)
        return [(w, h, rgba) for rgba, _delay in frames]
    if low.endswith(".png"):
        w, h, rgba = png_read(path)
        return [(w, h, rgba)]
    raise ValueError("formato não suportado: use .gif, .png ou um diretório de .png")


def assets_dirs(opts):
    """Diretórios de assets (preview + index.json), sem repetir o mesmo caminho real.

    Sem --assets vale o caminho antigo (ASSETS_OLED).
    """
    out = []
    for d in opts or [ASSETS_OLED]:
        real = os.path.realpath(os.path.expanduser(d))
        if real not in out:
            out.append(real)
    return out


def run(args):
    fps = args.fps
    if not (1 <= fps <= MAX_FPS):
        raise ValueError(f"--fps deve estar entre 1 e {MAX_FPS}")
    if not (1 <= args.max_frames <= 255):
        raise ValueError("--max-frames deve estar entre 1 e 255")
    aid = slugify(args.name)
    if not os.path.exists(args.input):
        raise ValueError(f"entrada inexistente: {args.input}")

    raw_frames = load_frames(args.input)
    total = len(raw_frames)
    if total > args.max_frames:
        step = (total - 1) / (args.max_frames - 1) if args.max_frames > 1 else 0
        idxs = sorted({round(i * step) for i in range(args.max_frames)})
        raw_frames = [raw_frames[i] for i in idxs]
        print(f"aviso: {total} frames, reduzido a {len(raw_frames)} (--max-frames)", file=sys.stderr)

    frames_bytes = []  # só bitmap; a paleta entra no C via ZMKX_OLED_PAL
    lits = []
    for w, h, rgba in raw_frames:
        lit = band_to_frame(band_lit(rgba, w, h, args.dither))  # 68x68, já girado 90 graus horário
        lits.append(lit)
        frames_bytes.append(pack_frame_c_bytes(lit))

    out_dir = os.path.join(OUT_C_DIR, aid)
    os.makedirs(out_dir, exist_ok=True)
    with open(os.path.join(out_dir, f"{aid}.c"), "w", encoding="utf-8") as f:
        f.write(c_source(aid, frames_bytes))
    with open(os.path.join(out_dir, f"{aid}.h"), "w", encoding="utf-8") as f:
        f.write(h_source(aid, len(frames_bytes), fps, rot90=True))

    # preview: branco = aceso, quase preto = apagado. Uma escrita por diretório de assets.
    scaled = [scale_nn(m, DISP_W, DISP_H, PREVIEW_SCALE) for m in lits]
    W, H = DISP_W * PREVIEW_SCALE, DISP_H * PREVIEW_SCALE
    first = bytes(255 if v else 16 for v in scaled[0])
    previews = []
    for assets in assets_dirs(getattr(args, "assets", None)):
        prev_dir = os.path.join(assets, aid)
        os.makedirs(prev_dir, exist_ok=True)
        gif_write(os.path.join(prev_dir, "preview.gif"), W, H, scaled,
                  [(16, 16, 16), (255, 255, 255)], max(1, round(100 / fps)))
        png_write_gray(os.path.join(prev_dir, "preview.png"), W, H, first)
        update_index(os.path.join(assets, "index.json"), {
            "id": aid,
            "name": args.name,
            "width": DISP_W,
            "height": DISP_H,
            "frames": len(frames_bytes),
            "fps": fps,
            "preview": f"{aid}/preview.gif",
            "framesDir": None,
            "mode": None,
            "custom": True,
        })
        previews.append(os.path.join(prev_dir, "preview.gif"))
    return {"ok": True, "id": aid, "frames": len(frames_bytes), "fps": fps,
            "source": os.path.join(out_dir, f"{aid}.c"),
            "preview": previews[0], "previews": previews}


class _Parser(argparse.ArgumentParser):
    def error(self, message):
        raise ValueError(message)


def main(argv=None):
    p = _Parser(description="Importa uma animação para o OLED do Sofle (ver README).")
    p.add_argument("--input", required=True, help="ficheiro .gif/.png ou diretório com .png")
    p.add_argument("--name", required=True, help="nome da animação")
    p.add_argument("--fps", required=True, type=int, help=f"frames por segundo (1..{MAX_FPS})")
    p.add_argument("--max-frames", type=int, default=MAX_FRAMES_DEFAULT,
                   help=f"limite de frames (omissão {MAX_FRAMES_DEFAULT})")
    p.add_argument("--dither", action="store_true", help="Floyd-Steinberg em vez de limiar")
    p.add_argument("--assets", action="append", metavar="DIR",
                   help="diretório de assets (prévia + index.json); pode repetir-se. "
                        "Omissão: ~/git/zmkx/assets/oled")
    try:
        args = p.parse_args(argv)
        result = run(args)
    except SystemExit:
        raise
    except Exception as e:  # noqa: BLE001 - devolve erro em JSON
        print(json.dumps({"ok": False, "error": str(e)}, ensure_ascii=False))
        return 1
    print(json.dumps(result, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())
