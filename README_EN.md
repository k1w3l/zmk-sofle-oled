# Sofle

- [Chinese](README.md)
- [English](README_EN.md)

## Update List

- 2024/12/21
  1. Added support for zmk-studio (just refresh the left hand to use).
- 2024/10/24
  1. Modified power supply mode to reduce power consumption.
  2. Fixed the automatic shut-off feature for RGB power supply.
- 2025/8/22
  1. update the soft off.When you press the keys Q, S and Z simultaneously and hold them for 2 seconds, the keyboard will enter a deep sleep state and cannot be awakened by pressing the keys. This function can be used when carrying it outside. The activation method is to press the reset switch once.
  2. This month, I also updated the ultra-thin versions of the corne and sofle cases. The frame and base plate have been thickened, and the opening of the reset switch has been adjusted, so that the reset switch can be easily pressed. At present, we are still conceptualizing how to design the shell with an inclined bracket.If you have carefully examined a PCB, you will notice that there are reserved interfaces for expansion IO. I wonder if anyone has been able to utilize them,I will try it！
  3. The GIF animations on the right-hand keyboard screen have been removed, which will significantly reduce the power consumption of the right-hand keyboard.

> If your  sofle was updated before 2025/8/22, please update to the latest firmware.
>

## Patches to zmk

The studio transport in zmk v0.3.0 has two bugs that freeze the keyboard or starve other threads. Both are fixed by `zmkx/patches/studio_tx_nospin.patch`, which lives in the zmkX module and is not part of the zmk checkout:

- `app/src/studio/uart_rpc_transport.c`: the tx ISR loops forever when the USB CDC ACM ring is full.
- `app/src/studio/rpc.c`: the RPC writer busy-spins holding `rpc_transport_mutex` when the tx ring is full.
- `app/src/rgb_underglow.c`: adds the fire lighting effect (`UNDERGLOW_EFFECT_FIRE`) from `zmkx/patches/underglow_fire.patch`; applied on both halves.

`zmkx/apply_zmk_patches.py` applies the patches. It is idempotent and runs in two places:

- `scripts/build-local.sh`, before `west build`.
- `zmkx/CMakeLists.txt`, on every configure, whether or not `CONFIG_ZMK_STUDIO_RPC` is set. The GitHub build (`.github/workflows/build.yml`) loads the module through `zephyr/module.yml`, so it gets the patch this way. The reusable workflow it calls has no hook for a custom step.

To revert the patch in a local checkout: `git -C zmk apply -R zmkx/patches/studio_tx_nospin.patch`.

## Contact Me

For 3D printed model files or any issues and malfunctions with the keyboard, please contact [380465425@qq.com](mailto:380465425@qq.com)

## Sofle Keymap

![Sofle键位图](keymap-drawer/eyelash_sofle.svg)
