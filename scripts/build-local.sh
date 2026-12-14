#!/usr/bin/env bash
# Build local dos firmwares ZMK do Sofle (lado esquerdo e direito).
# Uso: scripts/build-local.sh [left|right|all] [--pristine]
set -euo pipefail

usage() {
  echo "Uso: $0 [left|right|all] [--pristine]" >&2
  exit 2
}

TARGET="all"
PFLAG=(-p auto)
for arg in "$@"; do
  case "$arg" in
    left|right|all) TARGET="$arg" ;;
    --pristine) PFLAG=(-p always) ;;
    -h|--help) usage ;;
    *) echo "Argumento desconhecido: $arg" >&2; usage ;;
  esac
done

REPO="$(dirname "$(readlink -f "$0")")/.."
cd "$REPO"

# Venv com nanopb: o wrapper do protoc chama `env python3` e precisa de
# protobuf, grpcio-tools e pkg_resources (setuptools<81). O Python da sessão
# (3.15) não tem esses pacotes.
ZMK_NANOPB_VENV="${ZMK_NANOPB_VENV:-/home/kiwel/zmk/.venv-nanopb}"
# CMake 3.31: os scripts do Zephyr 3.5 quebram com CMake 4.x.
ZMK_CMAKE_DIR="${ZMK_CMAKE_DIR:-/home/kiwel/cmake-3.31.8-linux-x86_64}"
export ZEPHYR_SDK_INSTALL_DIR="${ZEPHYR_SDK_INSTALL_DIR:-/home/kiwel/zephyr-sdk-0.16.8}"
export ZEPHYR_TOOLCHAIN_VARIANT=zephyr
export PATH="$ZMK_NANOPB_VENV/bin:$ZMK_CMAKE_DIR/bin:$PATH"

if [[ ! -x "$ZMK_NANOPB_VENV/bin/python" ]]; then
  echo "ERRO: venv nanopb não encontrado em $ZMK_NANOPB_VENV" >&2
  echo "Crie com:" >&2
  echo "  uv venv --python 3.12 $ZMK_NANOPB_VENV" >&2
  echo "  uv pip install --python $ZMK_NANOPB_VENV/bin/python \"setuptools<81\" protobuf grpcio-tools" >&2
  exit 1
fi

if [[ ! -x "$ZMK_CMAKE_DIR/bin/cmake" ]]; then
  echo "ERRO: cmake não encontrado em $ZMK_CMAKE_DIR/bin/cmake (defina ZMK_CMAKE_DIR)" >&2
  exit 1
fi

WEST="${WEST:-west}"

# Correções no zmk (zmkx/patches/*.patch). Idempotente: patch já aplicado é
# pulado. O CMake do zmkx aplica o mesmo no configure; isto deixa explícito.
python3 "$REPO/zmkx/apply_zmk_patches.py" --zmk "$REPO/zmk" --nice-oled "$REPO/zmk-nice-oled" --patches "$REPO/zmkx/patches"

publish() {
  local side="$1"
  local src="build/$side/zephyr/zmk.uf2"
  local dst="firmware/local/eyelash_sofle_${side}.uf2"
  if [[ ! -f "$src" ]]; then
    echo "ERRO: $src não foi gerado" >&2
    exit 1
  fi
  mkdir -p firmware/local
  cp "$src" "$dst"
  echo "Firmware $side: $PWD/$dst ($(du -h "$dst" | cut -f1))"
}

build_left() {
  "$WEST" build "${PFLAG[@]}" -s zmk/app -d build/left -b eyelash_nano -S studio-rpc-usb-uart -- \
    -DSHIELD="eyelash_sofle_left nice_oled" -DZMK_CONFIG="$PWD/config" -DZMK_EXTRA_MODULES="$PWD" \
    -DCONFIG_ZMK_STUDIO=y -DCONFIG_ZMK_STUDIO_LOCKING=n ${ZMKX_EXTRA_CMAKE:-}
  publish left
}

build_right() {
  "$WEST" build "${PFLAG[@]}" -s zmk/app -d build/right -b eyelash_nano -- \
    -DSHIELD="eyelash_sofle_right nice_oled" -DZMK_CONFIG="$PWD/config" -DZMK_EXTRA_MODULES="$PWD"
  publish right
}

case "$TARGET" in
  left) build_left ;;
  right) build_right ;;
  all) build_left; build_right ;;
esac
