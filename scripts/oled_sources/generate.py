#!/usr/bin/env python3
"""Gera animacoes pixel-art 1-bit para o OLED 128x32 do Sofle (so stdlib).

Uso:  python3 generate.py

Para cada animacao cria uma pasta com frames NNN.png (branco = aceso), escreve
README.md, verifica todos os PNGs relendo-os com um decodificador minimo e gera
folhas de contato (2x) em /tmp/claude-1000/oled_sheets/<nome>.png.
"""
import math
import os
import random
import re
import struct
import zlib

W, H = 128, 32
HERE = os.path.dirname(os.path.abspath(__file__))
SHEET_DIR = "/tmp/claude-1000/oled_sheets"
TO_GRAY = bytes(255 if i else 0 for i in range(256))


# ---------------------------------------------------------------- raster ----

class Canvas:
    """Buffer 1-bit. Valores: 0 = apagado, 1 = aceso (branco), 2 = 'apaga' (usado
    para desenhar detalhes pretos dentro de formas brancas)."""

    def __init__(self):
        self.px = bytearray(W * H)

    def set(self, x, y, v=1):
        if 0 <= x < W and 0 <= y < H:
            self.px[y * W + x] = v

    def rect(self, x0, y0, x1, y1, v=1):
        """Retangulo preenchido, extremos inclusivos."""
        for y in range(max(0, y0), min(H - 1, y1) + 1):
            row = y * W
            for x in range(max(0, x0), min(W - 1, x1) + 1):
                self.px[row + x] = v

    def outline(self, x0, y0, x1, y1, v=1):
        self.rect(x0, y0, x1, y0, v)
        self.rect(x0, y1, x1, y1, v)
        self.rect(x0, y0, x0, y1, v)
        self.rect(x1, y0, x1, y1, v)

    def line(self, x0, y0, x1, y1, v=1):
        dx, dy = abs(x1 - x0), -abs(y1 - y0)
        sx, sy = (1 if x0 < x1 else -1), (1 if y0 < y1 else -1)
        err = dx + dy
        while True:
            self.set(x0, y0, v)
            if x0 == x1 and y0 == y1:
                break
            e2 = 2 * err
            if e2 >= dy:
                err += dy
                x0 += sx
            if e2 <= dx:
                err += dx
                y0 += sy
        return self

    def poly(self, pts, v=1):
        """Poligono preenchido (regra par-impar, amostragem no centro do pixel)."""
        ys = [p[1] for p in pts]
        n = len(pts)
        y_from = max(0, math.floor(min(ys)))
        y_to = min(H - 1, math.ceil(max(ys)))
        for y in range(y_from, y_to + 1):
            xs = []
            for i in range(n):
                (x0, y0), (x1, y1) = pts[i], pts[(i + 1) % n]
                if y0 <= y < y1 or y1 <= y < y0:
                    xs.append(x0 + (y - y0) * (x1 - x0) / (y1 - y0))
            xs.sort()
            for a, b in zip(xs[0::2], xs[1::2]):
                for x in range(math.ceil(a), math.floor(b) + 1):
                    self.set(x, y, v)

    def ellipse(self, cx, cy, rx, ry, v=1):
        for y in range(int(cy - ry) - 1, int(cy + ry) + 2):
            for x in range(int(cx - rx) - 1, int(cx + rx) + 2):
                if ((x - cx) / rx) ** 2 + ((y - cy) / ry) ** 2 <= 1.0:
                    self.set(x, y, v)

    def circle(self, cx, cy, r, v=1):
        self.ellipse(cx, cy, r, r, v)

    def shift(self, dx, dy):
        out = Canvas()
        for y in range(H):
            sy = y - dy
            if not 0 <= sy < H:
                continue
            for x in range(W):
                sx = x - dx
                if 0 <= sx < W:
                    out.px[y * W + x] = self.px[sy * W + sx]
        return out

    def composite(self, shape, halo=True):
        """Pinta 'shape' sobre a cena. Com halo, apaga 1px ao redor (contorno
        preto) para a silhueta branca se separar do fundo."""
        sp, dp = shape.px, self.px
        if halo:
            for i, v in enumerate(sp):
                if not v:
                    continue
                x, y = i % W, i // W
                for xx, yy in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
                    if 0 <= xx < W and 0 <= yy < H and not sp[yy * W + xx]:
                        dp[yy * W + xx] = 0
        for i, v in enumerate(sp):
            if v == 1:
                dp[i] = 1
            elif v == 2:
                dp[i] = 0


def thick_path(c, pts, widths, v=1):
    """Linha grossa: poligono ao longo de pts com meia-largura widths[i]."""
    left, right = [], []
    n = len(pts)
    for i, (x, y) in enumerate(pts):
        a = pts[max(0, i - 1)]
        b = pts[min(n - 1, i + 1)]
        dx, dy = b[0] - a[0], b[1] - a[1]
        length = math.hypot(dx, dy) or 1.0
        nx, ny = -dy / length, dx / length
        w = widths[i]
        left.append((x + nx * w, y + ny * w))
        right.append((x - nx * w, y - ny * w))
    c.poly(left + right[::-1], v)


# ------------------------------------------------------------------ PNG -----

def encode_png(path, w, h, flat):
    """flat: w*h bytes de cinza (0 ou 255)."""
    raw = bytearray()
    for y in range(h):
        raw.append(0)  # filtro "None"
        raw += flat[y * w:(y + 1) * w]

    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data
                + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))

    png = (b"\x89PNG\r\n\x1a\n"
           + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0))
           + chunk(b"IDAT", zlib.compress(bytes(raw), 9))
           + chunk(b"IEND", b""))
    with open(path, "wb") as f:
        f.write(png)


def frame_to_png(path, canvas):
    encode_png(path, W, H, bytes(canvas.px).translate(TO_GRAY))


def read_png(path):
    """Decodificador minimo: retorna (w, h, color_type, bit_depth, linhas)."""
    with open(path, "rb") as f:
        data = f.read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "assinatura PNG invalida"
    pos, idat = 8, []
    w = h = ctype = depth = None
    while pos < len(data):
        (ln,) = struct.unpack(">I", data[pos:pos + 4])
        tag = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + ln]
        (crc,) = struct.unpack(">I", data[pos + 8 + ln:pos + 12 + ln])
        assert zlib.crc32(tag + body) & 0xFFFFFFFF == crc, "CRC invalido"
        if tag == b"IHDR":
            w, h, depth, ctype, _, _, _ = struct.unpack(">IIBBBBB", body)
        elif tag == b"IDAT":
            idat.append(body)
        elif tag == b"IEND":
            break
        pos += 12 + ln
    raw = zlib.decompress(b"".join(idat))
    bpp = {0: 1, 2: 3, 4: 2, 6: 4}[ctype] * depth // 8
    stride = w * bpp
    rows, prev, i = [], bytearray(stride), 0
    for _ in range(h):
        f = raw[i]
        i += 1
        line = bytearray(raw[i:i + stride])
        i += stride
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if f == 0:
                pass
            elif f == 1:
                line[x] = (line[x] + a) & 255
            elif f == 2:
                line[x] = (line[x] + b) & 255
            elif f == 3:
                line[x] = (line[x] + ((a + b) >> 1)) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pred = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
                line[x] = (line[x] + pred) & 255
            else:
                raise ValueError("filtro PNG desconhecido %d" % f)
        rows.append(line)
        prev = line
    return w, h, ctype, depth, rows


def contact_sheet(frames, path, cols=4):
    gap = 8
    rows_n = (len(frames) + cols - 1) // cols
    sw = cols * 2 * W + (cols - 1) * gap
    sh = rows_n * 2 * H + (rows_n - 1) * gap
    flat = bytearray([60]) * (sw * sh)
    for i, fr in enumerate(frames):
        ox = (i % cols) * (2 * W + gap)
        oy = (i // cols) * (2 * H + gap)
        for y in range(H):
            line = bytearray()
            for v in fr.px[y * W:(y + 1) * W]:
                g = 255 if v else 0
                line += bytes((g, g))
            for dy in (0, 1):
                base = (oy + 2 * y + dy) * sw + ox
                flat[base:base + 2 * W] = line
    encode_png(path, sw, sh, bytes(flat))


# ------------------------------------------------------- shared scenery -----

GROUND_Y = 30
# Predios de um modulo de 64 px: (x, largura, altura).
BUILDINGS = [(0, 10, 10), (10, 8, 16), (18, 12, 8), (30, 7, 13),
             (37, 11, 18), (48, 8, 9), (56, 8, 12)]


def _lit(seed, r, c):
    h = (seed * 73856093 ^ r * 19349663 ^ c * 83492791) & 0xFFFF
    return h % 3 != 0


def draw_skyline(c, offset):
    """Skyline repetivel (modulo 64 px) deslocado por 'offset'."""
    for k in range(-1, 3):
        base = offset + k * 64
        for idx, (bx, bw, bh) in enumerate(BUILDINGS):
            x0 = base + bx
            if x0 + bw < 0 or x0 >= W:
                continue
            top = GROUND_Y - bh
            c.outline(x0, top, x0 + bw - 1, GROUND_Y - 1, 1)
            cols = [2, 5] if bw >= 8 else [2]
            for r, wy in enumerate(range(top + 2, GROUND_Y - 3, 3)):
                for ci, dx in enumerate(cols):
                    if _lit(idx * 17 + 1, r, ci):
                        c.rect(x0 + dx, wy, x0 + dx + 1, wy + 1, 1)


def draw_ground(c):
    c.rect(0, GROUND_Y, W - 1, GROUND_Y, 1)
    for x in range(0, W, 8):
        c.set(x + 2, GROUND_Y + 1, 1)


# ------------------------------------------------------ 1. kaiju_stomp -----

def kaiju_shape(cx, lift_l=0, lift_r=0, dx_l=0, dx_r=0,
                spikes_lit=5, mouth_open=False):
    """Kaiju original, de frente para a direita, pes na linha y=29.
    Espinhas dorsais (de cauda a cabeca): apagadas = contorno oco."""
    sh = Canvas()
    # tronco
    sh.poly([(cx - 6, 19), (cx + 5, 19), (cx + 7, 10), (cx + 5, 5),
             (cx - 5, 5), (cx - 7, 9)], 1)
    # pescoco + cabeca
    sh.poly([(cx + 2, 7), (cx + 2, 2), (cx + 5, 1), (cx + 8, 2),
             (cx + 8, 7)], 1)
    # bracinho
    sh.poly([(cx + 3, 11), (cx + 8, 12), (cx + 7, 15), (cx + 3, 14)], 1)
    # cauda (afila para tras e para baixo)
    thick_path(sh, [(cx - 5, 17), (cx - 10, 18), (cx - 15, 21),
                    (cx - 19, 25), (cx - 21, 28)],
               [3.2, 2.6, 2.0, 1.4, 0.8], 1)
    # focinho / boca
    if mouth_open:
        sh.poly([(cx + 7, 2), (cx + 10, 2), (cx + 10, 3), (cx + 7, 3)], 1)
        sh.poly([(cx + 6, 6), (cx + 10, 6), (cx + 10, 7), (cx + 6, 7)], 1)
    else:
        sh.poly([(cx + 7, 3), (cx + 10, 3), (cx + 10, 5), (cx + 7, 5)], 1)
    sh.set(cx + 5, 3, 2)  # olho
    # pernas e pes
    for hx, lift, dx in ((cx - 3, lift_l, dx_l), (cx + 3, lift_r, dx_r)):
        foot_y = 27 - lift
        thick_path(sh, [(hx, 18), (hx + dx * 0.5, 23), (hx + dx, foot_y)],
                   [2.4, 2.2, 2.0], 1)
        sh.poly([(hx - 3 + dx, foot_y), (hx - 3 + dx, foot_y + 2),
                 (hx + 3 + dx, foot_y + 2), (hx + 3 + dx, foot_y)], 1)
    # espinhas dorsais
    for k, yk in enumerate([17, 14, 11, 8, 5]):
        tri = [(cx - 5, yk - 2), (cx - 11, yk - 3), (cx - 5, yk + 2)]
        sh.poly(tri, 1)
        if k >= spikes_lit:  # apagada: miolo preto
            mx = sum(p[0] for p in tri) / 3.0
            my = sum(p[1] for p in tri) / 3.0
            inner = [(mx + (px - mx) * 0.55, my + (py - my) * 0.55)
                     for px, py in tri]
            sh.poly(inner, 2)
    return sh


def stomp_puff(c, x, stage):
    if stage == 0:
        pts = [(-9, 28), (-8, 27), (-7, 28), (7, 28), (8, 27), (9, 28)]
    else:
        pts = [(-12, 27), (-11, 26), (-10, 25), (-6, 25), (-3, 24),
               (12, 27), (11, 26), (10, 25), (6, 25), (3, 24)]
    for dx, y in pts:
        c.set(x + dx, y, 1)


def kaiju_stomp():
    CX = 40
    prof = [2, 4, 6, 6, 5, 3, 1]          # altura do pe durante o passo
    dxs = [0, 1, 1, 2, 1, 0, 0]           # avanco do pe durante o passo
    frames = []
    for f in range(16):
        # Direito sobe em 1..7 e pousa em 8; esquerdo sobe em 9..15 e pousa em 0.
        lift_r = prof[f - 1] if 1 <= f <= 7 else 0
        dx_r = dxs[f - 1] if 1 <= f <= 7 else 0
        lift_l = prof[f - 9] if 9 <= f <= 15 else 0
        dx_l = dxs[f - 9] if 9 <= f <= 15 else 0

        scene = Canvas()
        draw_skyline(scene, -4 * f)  # 4 px/frame * 16 = 64 px: loop perfeito
        draw_ground(scene)
        scene.composite(kaiju_shape(CX, lift_l, lift_r, dx_l, dx_r), halo=True)

        if f in (0, 8):  # pouso: poeira + tremor de tela
            land_x = CX - 3 if f == 0 else CX + 4
            stomp_puff(scene, land_x, 0)
        if f in (1, 9):
            land_x = CX - 3 if f == 1 else CX + 4
            stomp_puff(scene, land_x, 1)
        if f in (0, 8):
            scene = scene.shift(0, 1)
        frames.append(scene)
    return frames


# ------------------------------------------------------- 2. kaiju_beam -----

BEAM_SPIKES = [0, 1, 2, 3, 4, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 4, 3, 2, 1]
ORB_R = {5: 1, 6: 2, 7: 3, 8: 4, 9: 4, 10: 3, 11: 2}
# frame -> (x_fim, meia_largura, modo_dither)
BEAM = {9: (60, 1, None), 10: (92, 2, None), 11: (127, 3, None),
        12: (127, 3, None), 13: (127, 3, None), 14: (127, 3, None),
        15: (127, 2, None), 16: (127, 3, "checker"),
        17: (127, 2, "sparse"), 18: (127, 1, "dots")}


def _dither_keep(mode, x, y):
    if mode == "checker":
        return (x + y) % 2 == 0
    if mode == "sparse":
        return x % 2 == 0 and y % 2 == 0
    if mode == "dots":
        return x % 4 == 0 and y % 2 == 0
    return True


def kaiju_beam():
    CX = 22
    frames = []
    for f in range(20):
        scene = Canvas()
        draw_skyline(scene, 0)
        draw_ground(scene)
        mouth = f in range(7, 17)
        scene.composite(kaiju_shape(CX, spikes_lit=BEAM_SPIKES[f],
                                    mouth_open=mouth), halo=True)
        if f in ORB_R:
            orb = Canvas()
            orb.circle(CX + 12, 4, ORB_R[f], 1)
            scene.composite(orb, halo=True)
        if f in BEAM:
            x_end, hw, mode = BEAM[f]
            yc = 4
            for x in range(CX + 11, x_end + 1):
                # borda tremula: cada coluna com +-1 px, muda por frame
                j1 = (x * 31 + f * 17) % 3 == 0 if f >= 11 else False
                j2 = (x * 13 + f * 29) % 3 == 0 if f >= 11 else False
                top = yc - hw - (1 if j1 else 0)
                bot = yc + hw + (1 if j2 else 0)
                for y in range(top, bot + 1):
                    if 0 <= y < H and (mode is None or _dither_keep(mode, x, y)):
                        scene.set(x, y, 1)
        frames.append(scene)
    return frames


# --------------------------------------------------- 3. matrix_rain -----

GLYPHS = [
    ["111", "101", "101", "101", "111"],
    ["010", "110", "010", "010", "111"],
    ["111", "001", "111", "100", "111"],
    ["101", "101", "111", "001", "001"],
    ["111", "100", "111", "001", "111"],
    ["011", "100", "010", "001", "110"],
    ["111", "101", "111", "101", "101"],
    ["010", "101", "111", "101", "101"],
    ["101", "111", "010", "111", "101"],
    ["110", "101", "110", "101", "110"],
    ["001", "011", "101", "111", "001"],
    ["111", "010", "010", "010", "111"],
]


def _tail_keep(k, x, y):
    """Cauda: k=0 cheio, 1 xadrez, 2 esparso, 3 pontos."""
    if k == 0:
        return True
    if k == 1:
        return (x + y) % 2 == 0
    if k == 2:
        return x % 2 == 0 and y % 4 == 0
    if k == 3:
        return x % 4 == 0 and y % 4 == 0
    return False


def matrix_rain():
    rng = random.Random(1234)
    cols = []
    for col in range(32):
        active = rng.random() < 0.6
        cols.append((active, rng.randrange(H), rng.randint(3, 5)))
    frames = []
    for t in range(16):
        c = Canvas()
        for col, (active, y0, length) in enumerate(cols):
            if not active:
                continue
            head = (y0 + 2 * t) % H            # 2 px/frame * 16 = 32 px
            for k in range(length):
                top = (head - 6 * k) % H
                seed = col * 2654435761 + k * 40503 + t * 69069
                g = GLYPHS[(seed >> 7) % len(GLYPHS)]
                for gy in range(5):
                    for gx in range(3):
                        if g[gy][gx] != "1":
                            continue
                        px, py = col * 4 + gx, (top + gy) % H
                        if _tail_keep(k, px, py):
                            c.set(px, py, 1)
        frames.append(c)
    return frames


# ------------------------------------------------------ 4. starfield -----

def starfield():
    rng = random.Random(7)
    stars = []
    for _ in range(60):
        th = rng.random() * 2 * math.pi
        r = math.sqrt(rng.random())
        stars.append((math.cos(th) * r, math.sin(th) * r, rng.random() * 80))

    def z_at(z0, t):                  # 5 * 16 = 80: ciclo perfeito
        return 10 + ((z0 - 5 * t) % 80)

    def proj(u, v, z):
        return 64 + u * 640 / z, 16 + v * 160 / z

    frames = []
    for t in range(16):
        c = Canvas()
        for u, v, z0 in stars:
            z = z_at(z0, t)
            zp = z_at(z0, t - 1)
            x, y = proj(u, v, z)
            if 0 < zp - z < 20:              # rastro (sem o salto do ciclo)
                px_, py_ = proj(u, v, zp)
                c.line(round(px_), round(py_), round(x), round(y), 1)
            xi, yi = round(x), round(y)
            if z < 30:
                c.rect(xi, yi, xi + 1, yi + 1, 1)
            else:
                c.set(xi, yi, 1)
        frames.append(c)
    return frames


# ------------------------------------------------------ 5. ocean_wave -----

def wave_y(x, t):
    a = 2 * math.pi * (x - 4 * t) / 64.0   # 4 px/frame * 16 = 64 px
    return 18 + 3 * math.sin(a) + math.sin(2 * a + 0.7)


def ocean_wave():
    frames = []
    for t in range(16):
        c = Canvas()
        surf = [int(round(wave_y(x, t))) for x in range(W)]
        for x in range(W):
            ys = surf[x]
            for y in range(ys, H):
                d = y - ys
                if d == 0:
                    c.set(x, y, 1)
                elif d == 1:
                    if (x + y) % 2 == 0:
                        c.set(x, y, 1)
                elif d <= 3:
                    c.set(x, y, 1)
                elif y % 2 == 0:
                    c.set(x, y, 1)
            if ys <= 15:                      # espuma na crista
                if x % 2 == 0:
                    c.set(x, ys - 1, 1)
                if ys <= 14 and x % 4 == 0:
                    c.set(x, ys - 2, 1)
        c.circle(112, 7, 3, 1)                 # lua
        # barco: casco branco com contorno preto por cima da agua
        bx = 96
        bob = int(round(0.8 * math.sin(2 * math.pi * t / 16.0)))
        bt = surf[bx] - 3 + bob
        boat = Canvas()
        boat.poly([(bx - 7, bt), (bx + 7, bt), (bx + 5, bt + 3),
                   (bx - 5, bt + 3)], 1)
        boat.line(bx, bt, bx, bt - 11, 1)
        boat.poly([(bx + 1, bt - 10), (bx + 1, bt - 1), (bx + 9, bt - 1)], 1)
        boat.poly([(bx - 1, bt - 7), (bx - 1, bt - 1), (bx - 6, bt - 1)], 1)
        c.composite(boat, halo=True)
        frames.append(c)
    return frames


# -------------------------------------------------- 6. pixel_cat_run -----

def pixel_cat_run():
    frames = []
    dash = [1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0]
    pebble = [1, 1, 0, 0, 0, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0]
    bob_tab = [0, -1, -1, 0, 0, -1, -1, 0]
    for f in range(8):
        c = Canvas()
        # chao: linha tracejada e pedrinhas rolando 2 px/frame * 8 = 16 px
        for x in range(W):
            if dash[(x + 2 * f) % 16]:
                c.set(x, 28, 1)
            if pebble[(x + 2 * f) % 16]:
                c.set(x, 30, 1)
        bx, by = 64, 14 + bob_tab[f]
        c.ellipse(bx, by, 12, 6, 1)                      # corpo
        c.circle(bx + 14, by - 6, 5, 1)                  # cabeca
        c.poly([(bx + 10, by - 8), (bx + 10, by - 15), (bx + 15, by - 10)], 1)
        c.poly([(bx + 15, by - 10), (bx + 19, by - 15), (bx + 19, by - 8)], 1)
        c.poly([(bx + 17, by - 6), (bx + 21, by - 5), (bx + 17, by - 3)], 1)
        c.set(bx + 15, by - 7, 0)                        # olho
        # cauda: onda suave
        tip_y = by - 14 + int(round(2 * math.sin(2 * math.pi * f / 8.0)))
        thick_path(c, [(bx - 11, by - 2), (bx - 16, by - 4),
                       (bx - 19, by - 8), (bx - 19, tip_y)],
                   [2.0, 1.6, 1.4, 0.9], 1)
        # patas em trote diagonal (pares opostos)
        th = 2 * math.pi * f / 8.0
        for hx, phase in ((bx - 7, th), (bx + 6, th + math.pi),
                          (bx - 7, th + math.pi), (bx + 6, th)):
            s = 3.0 * math.sin(phase)
            lift = max(0.0, 3.0 * math.cos(phase))
            hip = (hx, by + 4)
            foot = (hx + s, 27 - lift)
            mid = ((hip[0] + foot[0]) / 2.0, (hip[1] + foot[1]) / 2.0 + 1)
            thick_path(c, [hip, mid, foot], [1.3, 1.2, 1.3], 1)
        frames.append(c)
    return frames


# -------------------------------------------------------------- main -------

ANIMATIONS = [
    dict(name="kaiju_stomp", n=16, fps=8, fn=kaiju_stomp,
         desc="An original generic kaiju (dorsal spikes, tail, upright stance) "
              "walks in place while a small skyline scrolls behind it. Each "
              "foot landing kicks up a dust puff and shakes the screen by 1 px."),
    dict(name="kaiju_beam", n=20, fps=10, fn=kaiju_beam,
         desc="The same kaiju stands on the left. Its dorsal spikes light up "
              "one by one from tail to head, a charge orb grows at the mouth, "
              "then a wide beam with a jittering edge fires to the right and "
              "breaks up into dither before fading."),
    dict(name="matrix_rain", n=16, fps=12, fn=matrix_rain,
         desc="Falling columns of 3x5 glyph blocks, each with a bright head and "
              "a tail that fades through checker and sparse dither patterns. "
              "Seamless: each column falls exactly one screen height in 16 frames."),
    dict(name="starfield", n=16, fps=12, fn=starfield,
         desc="Warp-speed starfield: stars stream out from the centre with "
              "perspective. Near stars are 2x2 blocks with motion streaks; the "
              "depth cycle repeats exactly every 16 frames."),
    dict(name="ocean_wave", n=16, fps=8, fn=ocean_wave,
         desc="A rolling sea with a dithered surface edge, deep-water hatching "
              "and a foam crest that travels across the screen. A small sailboat "
              "rides the swell and bobs on a 16-frame cycle."),
    dict(name="pixel_cat_run", n=8, fps=10, fn=pixel_cat_run,
         desc="An original small cat running in place (diagonal trot, bobbing "
              "body, wagging tail) over a scrolling dashed ground line with "
              "pebbles; the ground shifts 2 px per frame so the loop is exact."),
]


def verify_png(path):
    w, h, ctype, depth, rows = read_png(path)
    assert (w, h) == (W, H), "%s: tamanho %dx%d" % (path, w, h)
    assert ctype in (0, 2, 6) and depth == 8, "%s: formato" % path
    if ctype != 0:
        raise AssertionError("%s: esperado grayscale" % path)
    for row in rows:
        assert set(row) <= {0, 255}, "%s: valor fora de 0/255" % path


def main():
    readme = ["# OLED animation sources", "",
              "Generated by `generate.py` (stdlib only). Frames are 128x32,",
              "pure black (off) / white (lit), named `NNN.png`. Loops are seamless:",
              "the last frame flows into the first.", "",
              "| Animation | Frames | Suggested fps | Description |",
              "|---|---|---|---|"]
    for anim in ANIMATIONS:
        folder = os.path.join(HERE, anim["name"])
        os.makedirs(folder, exist_ok=True)
        for old in os.listdir(folder):      # limpa frames antigos desta pasta
            if re.fullmatch(r"\d{3}\.png", old):
                os.remove(os.path.join(folder, old))
        frames = anim["fn"]()
        assert len(frames) == anim["n"], "%s: %d frames" % (anim["name"], len(frames))
        for i, fr in enumerate(frames):
            frame_to_png(os.path.join(folder, "%03d.png" % i), fr)
        for name in sorted(os.listdir(folder)):
            if re.fullmatch(r"\d{3}\.png", name):
                verify_png(os.path.join(folder, name))
        count = len([n for n in os.listdir(folder) if re.fullmatch(r"\d{3}\.png", n)])
        assert count == anim["n"], "%s: %d PNGs em disco" % (anim["name"], count)
        contact_sheet(frames, os.path.join(SHEET_DIR, anim["name"] + ".png"))
        readme.append("| `%s/` | %d | %d | %s |" % (anim["name"], anim["n"],
                                                     anim["fps"], anim["desc"]))
        print("%-16s %2d frames  %2d fps  ok" % (anim["name"], anim["n"], anim["fps"]))
    with open(os.path.join(HERE, "README.md"), "w") as f:
        f.write("\n".join(readme) + "\n")
    print("README.md written; contact sheets in", SHEET_DIR)


if __name__ == "__main__":
    main()
