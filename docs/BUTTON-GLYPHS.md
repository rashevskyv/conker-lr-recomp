# Button glyphs and confirm/cancel (Conker)

## Wanted

1. On-screen button icons in the style of the pad in hand, by position: Switch
   (default on Switch builds), Xbox, PlayStation. Option `button_glyphs=switch|xbox|ps`
   in `clx_options.txt` and in the settings menu.
2. In menus only (title, front end, dialogs, pause menu): confirm on the right
   button (Switch A) and cancel on the bottom one (Switch B), as Nintendo does;
   gameplay unchanged. Option `menu_confirm=nintendo|xbox` (default nintendo on
   Switch). The icons must match.

## Done (main e0b4167, NRO 0.42)

Item 1, for the icons seen in tests:

- Conker draws its icons from small DXT5 textures: A B X Y 32x32, the triggers
  (L, R) and six thumbstick frames 64x64. They appear in text (tags), on the
  pause board and in tutorials.
- Text tags: names at table 0x006B9D98, codes at 0x006B9E28: A FFA8, B FFA9,
  X FFBC, Y FFBD, JOYSTICK FFBE, Z FFAE, L FFAF, R FFB0, ARROW_LEFT/RIGHT/UP/DOWN
  FFAA-FFAD (0xFFA1-0xFFA7 colours and effects, 0xFFB2-0xFFBB symbols).
  The tag expander is 0x001F3110; 0x001F3600 registers one drawer per code.
- The button drawers (0x001F4760 onwards) pass descriptors (0x0058DC24 onwards)
  of {name, texture} entries: `a_butt`, `b_butt`, `x_butt`, `y_butt`, `l_butt`,
  `r_butt`, `z_but_1`, `s_butt`, `i_butt`, `g_butt`, `d_butt`, `joystick100..105`,
  the arrow borders. The game loads them by name with 0x00075E90. The pause board
  uses the same textures through its own model.
- The port replaces them by the hash of their decoded pixels, so every place that
  draws them is covered (`src/clx_buttons.c`; toolkit hook `nv2a_tex_hook` after
  each decoded texture, GL and Vulkan). The art is our own drawing:
  `tools/make_glyphs.py` -> `src/clx_glyphs.h`, preview `docs/glyphs_preview.png`.
- Find more icon textures with `RECOMP_TEX_DUMP=<dir>`: each decoded texture is
  written once as `<hash>_<w>x<h>_f<fmt>.bmp`. Add their hashes to `k_icons`.

## Not done

- Icons not seen in a test yet: Z, the arrows, Start/Back, white/black. Plan:
  put their tags into a text line (`tools/caff_text.py set`, see CLAUDE.md
  "Button icons"), dump, add the hashes and glyphs.
- The Xbox controller picture on the pause menu's Options page (256x256 DXT1,
  hash 4884f6...): needs a drawn Switch controller.
- A live change of `button_glyphs` (now after a restart): the renderers would
  have to re-upload the replaced textures.
- Item 2, confirm/cancel in menus: not started. Plan: the menus read buttons
  through the UI word at 0x00776238 (built by 0x001FAB90: A 0x10, B 0x20, X 0x1000,
  Y 0x2000, triggers 0x4000/0x8000). Swap A and B there while a menu state is
  active ([0x00776574] = 3 title menus; check the pause menu and dialogs), not in
  the pad block the gameplay reads (0x00763260 / [0x806FD8]). Then the icon
  mapping changes too: with the swap, Xbox A (confirm) is drawn as Switch A.
  Fallback if menus also read the raw pad: a global swap, which moves the
  gameplay buttons too (tell the user).
