# Animações do OLED (zmk-nice-oled) e importador

Documento de referência para as animações do OLED do Eyelash Sofle: formato
usado pelo `zmk-nice-oled`, limites e o caminho para adicionar uma animação nova.
Os números abaixo foram lidos do código (`zmk-nice-oled/` e
`boards/shields/eyelash_sofle/eyelash_sofle.dtsi`). Onde é estimativa, está dito.

## 1. Display

| Item | Valor | Fonte |
|---|---|---|
| Controlador | SSD1306 (`solomon,ssd1306fb`), I2C `0x3c` | `eyelash_sofle.dtsi` linhas 157-161 |
| Resolução | **128 x 32** px | `eyelash_sofle.dtsi` (`width = <128>; height = <32>;`) |
| Profundidade de cor | **1 bpp** (`LV_COLOR_DEPTH_1`, `LV_Z_BITS_PER_PIXEL 1`) | `Kconfig.defconfig` |
| Rotação | nenhuma no devicetree do Sofle; as variantes `_90/_180/_270` existem para outros layouts | `luna_images.c` |
| Inversão | opcional, `CONFIG_NICE_OLED_WIDGET_INVERTED` | `Kconfig.defconfig` |

Frames maiores que 32 px de altura (crystal, head, cat, spaceman, pokemon,
samurai com 69x68; bongo com 26x50; vim com 160x68) são cortados ou ficam
centrados e cortados na tela 128x32. Só cabem inteiros os de 32 px de altura
(`luna` `_90`, 24x32, e `bongo_128x32`, 128x32).

## 2. Formato das imagens

As animações são arrays C `lv_img_dsc_t` (LVGL v8), com formato
`LV_IMG_CF_INDEXED_1BIT`. Exemplo real (`assets/crystal.c`):

```c
const LV_ATTRIBUTE_MEM_ALIGN uint8_t crystal_16_map[] = {
    0xff, 0xff, 0xff, 0xff,   /* cor do índice 0 (B,G,R,A) = branco */
    0x00, 0x00, 0x00, 0xff,   /* cor do índice 1 = preto */
    /* bitmap: linhas de ceil(w/8) bytes, bit mais significativo primeiro */
};
const lv_img_dsc_t crystal_16 = {
    .header.cf = LV_IMG_CF_INDEXED_1BIT,
    .header.always_zero = 0,
    .header.reserved = 0,
    .header.w = 69,
    .header.h = 68,
    .data_size = 620,            /* 8 de paleta + 9*68 de bitmap */
    .data = crystal_16_map,
};
```

- `data_size` = 8 + `ceil(w/8)` * `h`.
- Pixel com bit 0 usa o índice 0 (branco, aceso). Bit 1 usa o índice 1 (preto, apagado).
  Com a paleta não invertida, "aceso" = bit 0.
- Ordem dos bits: MSB primeiro. A validação de `preview.png` mostrou que o `vim` sai na orientação certa.
- Um frame do Sofle ocupa **520 bytes** (8 paleta + 512 bitmap para 128x32).

## 3. Frames, tempo e limites

- Sequências são arrays de ponteiros `const lv_img_dsc_t *X_imgs[]`.
- O widget usa `lv_animimg` (`widgets/animation.c`). `lv_animimg_set_src(art, X_imgs, N)` e
  `lv_animimg_set_duration(art, <ms>)`, com `LV_ANIM_REPEAT_INFINITE`. **`<ms>` é a duração de um ciclo completo
  de todos os N frames**, não por frame. Portanto `fps = N / (ms / 1000)`.
- Duração por animação de origem: `CONFIG_NICE_OLED_WIDGET_ANIMATION_PERIPHERAL_MS`
  (`Kconfig.defconfig`): pokemon 10000, head 4800, spaceman 4800, cat 960. Luna e bongo
  usam constantes próprias em `widgets/luna.c` (200/960 ms) e `widgets/bongo_cat.c`
  (10000/2000/500/200 ms, por estado de WPM).
- **Limite de frames sugerido: 64.** 64 frames a 128x32 (520 B cada) são ~33 KB de flash. Para comparação,
  o conjunto pokemon (48 frames a 69x68, ~1,4 KB cada) já ocupa ~66 KB. O importador usa 64 como omissão
  e reduz uniformemente acima disso.
- **Limite de fps: 30** (o importador recusa valores fora de 1..30). Estimativa, não medida:
  um refresh completo do SSD1306 são 512 B por I2C. Com o barramento habitual a 400 kHz
  isto cabe em ~15-20 ms por atualização, por isso **10-12 fps** é um valor prático. Acima de ~15 fps
  o display pode ficar atrasado em relação ao timer do LVGL.
- RAM: os frames ficam em flash (`const`). `lv_animimg` só guarda ponteiros, por isso
  o custo em RAM é desprezível.

## 4. Conjuntos existentes e modos do plugin

Exportados por `zmkx/assets/oled/export_previews.py` para `zmkx/assets/oled/index.json`.

| id | Ficheiro | Frames | Tamanho | fps | Modo plugin |
|---|---|---|---|---|---|
| `luna` | `luna_images.c` (`dog_walk1/2_90`) | 2 | 24x32 | 10 | 0 Luna |
| `luna_run` | `luna_images.c` (`dog_run1/2_90`) | 2 | 24x32 | 10 | - |
| `luna_sit` | `luna_images.c` (`dog_sit1/2_90`) | 2 | 24x32 | 2.08 | - |
| `bongo` | `bongo_cat_images.c` (todos) | 17 | 26x50 | 8.5 | 1 Bongo |
| `estatico` | `vim.c` (`vim`) | 1 | 160x68 | 1 | 2 Estático |
| `bongo_128x32` | `responsive_bongo_cat_images_128x32.c` | 8 | 128x32 | 8 (est.) | - |
| `crystal` | `crystal.c` | 16 | 69x68 | 4 (est.) | - |
| `head` | `head.c` | 16 | 69x68 | 3.33 | - |
| `cat` | `cat.c` | 8 | 69x68 | 8.33 | - |
| `spaceman` | `spaceman.c` | 20 | 69x68 | 4.17 | - |
| `pokemon` | `pokemon.c` | 48 | 69x68 | 4.8 | - |
| `samurai` | `samurai.c` | 17 | 69x68 | 8 (est.) | - |
| `vip_marcos` | `vip_marcos.c` | 1 | 140x68 | 1 | - |

- "est." = fps estimado, sem timing fixo no código (campo `fpsSource` em `index.json`).
- `luna_sit`: o widget idle usa 960 ms para o ciclo de 2 frames, logo ~2 fps.
- Os `luna_*` usam só a variante `_90`, que é a usada pelo `luna.c`. As variantes de 0 graus
  com 32x22 declaradas no header não batem com o tamanho dos dados. Foram ignoradas.
- Os modos 0/1/2 correspondem aos widgets de WPM do firmware (`luna.c`, `bongo_cat.c`) e à imagem fixa `vim`.
  Os restantes não têm modo no plugin.

## 5. Como ligar uma animação nova ao build (passo manual)

O importador **não** liga a animação ao build. Estes passos ficam para quem
for fazer o firmware, porque mexem em ficheiros do módulo `zmk-nice-oled`. Sofle
é o alvo. `<id>` é o nome devolvido pelo importador (`zmkx/oled_anims/<id>/<id>.c` e `.h`).

1. **Código C.** Copiar `<id>.c` e `<id>.h` para
   `zmk-nice-oled/boards/shields/nice_oled/assets/` (caminho mais simples), ou
   referenciar o caminho em `zmkx/oled_anims/` a partir do CMake. Adicionar a fonte ao
   `CMakeLists.txt` do shield, no ramo `else()` de `NOT CONFIG_ZMK_SPLIT OR ..._CENTRAL`
   (onde estão `assets/crystal.c` e os restantes sets do periférico):
   `zephyr_library_sources_ifdef(CONFIG_NICE_OLED_WIDGET_ANIMATION_PERIPHERAL_<ID_UPPER> assets/<id>.c)`.
   Isto depende de `zephyr_library_sources_ifdef`. Confirmar com o `CMakeLists` atual.
2. **Kconfig.** Em `Kconfig.defconfig`, dentro de `NICE_OLED_WIDGET_ANIMATION_PERIPHERAL`:
   `config NICE_OLED_WIDGET_ANIMATION_PERIPHERAL_<ID_UPPER>` (bool, com texto de menu) e
   `default <N*1000/fps>` em `NICE_OLED_WIDGET_ANIMATION_PERIPHERAL_MS`. Exemplo: 12 frames a 12 fps dá 1000 ms.
3. **`widgets/animation.c`.** Em ambos os blocos:
   - Declarações: `#elif IS_ENABLED(CONFIG_NICE_OLED_WIDGET_ANIMATION_PERIPHERAL_<ID_UPPER>)`
     com `extern const lv_img_dsc_t *zmkx_oled_<id>_imgs[];` (no `.h` gerado).
   - `draw_animation`: `#elif ... lv_animimg_set_src(art, (const void **)zmkx_oled_<id>_imgs, <N>);`
     `<N>` é o número de frames (também `ZMKX_OLED_<ID_UPPER>_FRAMES` no `.h`).
4. **`nice_oled.conf` / overlay.** Confirmar que `CONFIG_NICE_OLED_WIDGET_ANIMATION_PERIPHERAL` está ativo
   e que `..._PERIPHERAL_<ID_UPPER>` está selecionado. A seleção é em tempo de compilação (um choice).
5. **Build e flash.** Não é feito aqui. A escolha da animação é fixa no firmware: trocar
   de animação exige recompilar e gravar.

Limitação: como o nice_oled escolhe uma animação por build (Kconfig choice), o plugin não
troca de animação em tempo de execução. Para isso seria preciso um canal no proto
(fora do âmbito deste trabalho).

## 6. Importador: `scripts/oled-anim.py`

```
python3 scripts/oled-anim.py --input <ficheiro.gif | diretório com .png> --name "<nome>" --fps <n> [--max-frames 64] [--dither]
```

- Entrada: GIF (decodificado em stdlib, com LZW, disposal e entrelaçamento), um PNG, ou um diretório de PNG (ordenado por nome).
- Conversão: composição sobre preto, letterbox para 128x32 (nearest), recorte das 68 colunas
  centrais, faixa 68x32 no meio de um quadro **68x68** e **rotação de 90° no sentido horário**
  (a orientação das originais, como o gato: o widget desenha num canvas retrato que o
  nice_oled gira para o painel). Depois, binarização. Limiar 128 por omissão. `--dither` usa
  Floyd-Steinberg. O branco é aceso. O `.h` gerado traz `ZMKX_OLED_<ID>_ROT90 1`.
- Frames: se houver mais que `--max-frames` (omissão 64, máximo 255), são escolhidos uniformemente.
- Saída: `zmkx/oled_anims/<id>/<id>.c` e `<id>.h` (dentro de `/home/kiwel/zmk/zmk-sofle-oled/`). O `<id>` é o nome em slug.
  Também grava `~/git/zmkx/assets/oled/<id>/preview.gif` (+ `preview.png`) e acrescenta a entrada
  em `index.json` com `"custom": true` e `"mode": null`. Uma entrada com o mesmo id é substituída.
- Saída no terminal: uma linha JSON. `{"ok": true, "id": ..., "frames": N, "fps": f, ...}` ou
  `{"ok": false, "error": "..."}` com código de saída 1.
- Só stdlib (zlib/struct). Não usa Pillow, que não está instalado.

Validado com um GIF de 16 frames gerado no próprio teste (fundo xadrez e bola a mover-se):
- `identify` (ImageMagick) e `ffprobe` leem o preview com 16 frames.
- Os bitmaps gerados no `.c` correspondem bit a bit aos frames convertidos (16/16).
- `gcc -fsyntax-only` aceita o `.c`/`.h` com um `lvgl.h` mínimo (não é o LVGL real).
- O teste foi removido do `index.json` e das pastas de saída depois da verificação.

### Ajuste de animações já importadas

- `scripts/oled-resize.py`: recorta o centro de frames 128x32 antigos e centraliza em 68x68
  (a área útil do widget periférico). Pula o que já está 68x68.
- `scripts/oled-rotate.py`: gira cada frame 68x68 90° no sentido horário e grava
  `ZMKX_OLED_<ID>_ROT90 1` no `.h`; se o define já existe, não gira outra vez.
- Os dois refazem `preview.gif/png` em `assets/oled/<id>/`.

## 7. Export de previews: `assets/oled/export_previews.py`

Reexecutável. Lê os `.c` de `zmk-nice-oled/boards/shields/nice_oled/assets/`, e gera
`assets/oled/<id>/{preview.gif, preview.png, frames/}` e `index.json`.
Preserva as entradas `custom` do importador que continuem a existir.
