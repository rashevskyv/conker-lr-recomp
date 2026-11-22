# Settings menu and controls

## In-game settings menu

Open and close it with **Back**: on the Switch the **−** (Minus) button, on an
Xbox-style pad **Back/View**, on a PC keyboard **Esc**. The game never
sees this button (on the Xbox it only opened the Xbox Live sign-up).

While the menu is open the game gets no input; it keeps running (a cutscene
goes on). Up/down choose a line, left/right or A change it, **B** or **Back**
closes it. Closing saves `clx_options.txt`.

| Line | Values | Takes effect |
|---|---|---|
| Controller (PC) | pad 1's name, or NONE ("plug in or pair a pad"); left/right make the next pad pad 1 | at once |
| Aspect | 4:3, 16:9 (Hor+: a wider view; HUD stretched) | at once |
| Frame rate | 30, 60 (60 is experimental) | after a restart |
| Camera | classic, free (no swing back behind Conker) | at once |
| Invert camera up/down | off, on | at once |
| Gyro aim (Switch) | off, on: turn the console or the pad to aim (slingshot, frying pan, bat), on top of the right stick | at once |
| Gyro sensitivity (Switch) | 50 to 300 %: 100 turns the aim as far as the pad turns | at once |
| Gyro flip left/right, up/down (Switch) | off, on: reverse a gyro direction (`gyro_invert_x`, `gyro_invert_y`) | at once |
| Subtitle box | wide (40 characters x 6 lines), classic (the game's 20 x 4) | at once |
| FPS counter | off, on | at once |
| Button icons | Switch, Xbox, PlayStation (default: Switch on the Switch, Xbox on a PC) | after a restart |
| Volume | 0 to 100 | at once |
| Scale handheld / docked (Switch), Render scale (PC) | render scale in % | Vulkan at once; OpenGL after a restart |
| Anisotropic filter | 1, 2, 4, 8, 16 (Vulkan build only) | at once |
| FXAA | off, on (Vulkan build only) | at once |
| Remap controller (PC) | A: press the input for each control in turn (A B X Y, white, black, triggers, Start, stick clicks, d-pad); Back cancels, the ones done stay | at once, saved as `pad_<control>=` |
| Remap keyboard (PC) | the same for keys, plus the two sticks' directions; Esc cancels | at once, saved as `key_<control>=` |
| Reset controls (PC) | A: default keys and pad buttons, the `key_`/`pad_` lines removed | at once |
| Exit game | A, then A again ("PRESS A AGAIN"): saves and quits | — |

The list scrolls (about 11 lines at once). On a PC the window's close button
and Alt+F4 also quit (the settings are saved if the menu is open).

**Vertical aim (slingshot, frying pan, bat).** One rule moves the stick and the gyro. The game's own Invert Aim (pause Options, on by default) and **Invert camera up/down** (`camera_invert_y`) decide it together. The stick up and the far edge of the pad up always do the same thing.

| Game Invert Aim | Invert camera up/down | Stick up and pad up look |
|---|---|---|
| on (default) | off | down |
| on (default) | on | up |
| off | off | up |
| off | on | down |

Gyro flip up/down (`gyro_invert_y`) is an extra reverse for the gyro only. Keep it off, or the gyro goes against the stick. Left/right is not changed: the gyro turns the aim as the pad turns, and `gyro_invert_x` reverses it.

## Skipping movies and cutscenes

A, START (+) or L skips a cutscene, also one seen for the first time; the
first press only shows "SKIP THIS CUTSCENE? PRESS AGAIN", and a second press
within 3 seconds skips it. Cutscenes the game marks unskippable play to the
end. The boot movie and other movies work the same way with A or START
("SKIP THIS MOVIE? PRESS AGAIN"). `CLX_SKIP_CUTSCENES` in `clx_env.txt`:
`press` (default), `all` (also the unskippable ones), `1` (every cutscene
ends at once), `0` (the game's own rules).

## clx_options.txt

On the Switch: `sdmc:/switch/clx/clx_options.txt`. On a PC: `clx_options.txt` in
the working directory, or the path in `CLX_OPTIONS`. One `key=value` per line;
the keys are listed in `src/clx_options.c`. Lines the menu does not own are
kept when it saves. A variable set in `clx_env.txt` (for example `CLX_ASPECT`)
wins over the file at start, except `fps_counter` and `volume`.
PC only: `fullscreen=borderless|window` (Alt+Enter or F11 toggles) and `mouse=0|1`
(native mouse camera, default on; F8 releases/captures it).

## Button icons

The game draws Xbox button icons (pause board, speech bubbles, tutorials).
With `button_glyphs=switch` (or `ps`) they are drawn as the button at the
same place on the pad in hand: the Xbox bottom button A becomes the Switch's
B (PlayStation ✕), B becomes A (○), X becomes Y (□), Y becomes X (△); the
triggers become ZL/ZR (L2/R2) and the stick a plain stick. The glyphs are the
port's own drawings (`tools/make_glyphs.py`, preview `docs/glyphs_preview.png`),
matched to the game's icon textures by the hash of their pixels
(`src/clx_buttons.c`). Not replaced yet: the Xbox controller picture on the
pause menu's Options page, and icons that have not been seen in a test (Z,
the arrows, Start/Back, white/black).

## PC controls

Any SDL2 game controller works (XInput, DirectInput, Switch Pro, DualShock);
pads can be plugged in and out while the game runs. The keyboard is always
pad 1, together with a pad there.

| Keys | Xbox pad |
|---|---|
| W A S D | left stick (move) |
| arrows, I J K L | right stick (camera) |
| Space | A |
| E | B |
| Q | X |
| R | Y |
| Z / X | white / black |
| Left Shift / Left Ctrl | left / right trigger |
| Enter | Start |
| Esc | Back (the settings menu) |
| C / V | left / right stick click |
| 1 2 3 4 | d-pad up / down / left / right |

Change a key in `clx_options.txt` with `key_<control>=<key name>`, for example
`key_a=Return` or `key_rs_up=Keypad 8` (SDL key names). Controls: `up down
left right start back lthumb rthumb a b x y black white lt rt ls_up ls_down
ls_left ls_right rs_up rs_down rs_left rs_right`. A binding replaces both
default keys of that control.

Pad buttons work the same way: `pad_<control>=<SDL game-controller input>`,
for example `pad_a=b`, `pad_lt=leftshoulder`, `pad_black=+righty` (an axis
half: `+` or `-` and the axis name). Controls: `up down left right start
lthumb rthumb a b x y black white lt rt`; Back stays the menu button. The
menu's Remap lines write these lines; Reset controls removes them.

### PC mouse camera and fullscreen

The PC build reads relative mouse motion and feeds it through the game's own
right-stick input, so the camera follows the mouse with the game's normal
camera logic. It uses the free camera, so the view stays where you point it.

| Input | Action |
|---|---|
| Mouse | camera |
| F8 | release / capture the mouse |
| Esc | settings menu (the mouse is released while it is open) |
| Alt+Enter, F11 | borderless fullscreen on / off |

The mouse is captured only while the game has focus and the in-game camera is
active, so the title screen and menus use a normal pointer.

Settings live in `clx_mouse_options.txt` next to the executable:

| Key | Meaning |
|---|---|
| `sensitivity` | degrees of rotation per mouse pixel (default 0.06) |
| `sensitivity_y` | the same vertically (0 or absent: use `sensitivity`) |
| `invert_x` | `1` reverses left/right |
| `invert_y` | `1` = mouse up looks up (the shipped default); `0` = inverted |
| `aim_gain` | extra gain while a weapon's aim camera is active (default 1.8) |

The mouse also drives the weapon aim camera (frying pan, baseball bat); the
slingshot's aim and the vehicles keep the pad. The aim camera turns more
slowly than the normal one, hence `aim_gain`.

Start the Windows build with `clx.bat` (`clx.sh` on Linux). Mouse and borderless
fullscreen are enabled from `clx_options.txt` with `mouse=1` and
`fullscreen=borderless`; both are in the shipped PC options file.

Not yet: a window-size setting.
