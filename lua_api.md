# botox cs2 lua api

Lua 5.4 scripting for botox cs2. Scripts draw on screen, read and change user commands, listen to game events, read and write every botox setting, read any schema field, and read/write/call raw memory.

Same names as the csgo api, so most csgo scripts load. Functions with no cs2 version yet are **stubs**: they return `nil` and print `lua: <name> unsupported on cs2` to the game console once. Each one is marked **stub** below.

- [Quick start](#quick-start)
- [How scripts run](#how-scripts-run)
- [callbacks](#callbacks) - [ui](#ui) - [render](#render) - [image](#image) - [entities](#entities) - [entity](#entity)
- [cmd](#cmd) - [event](#event) - [model](#model) - [engine](#engine) - [globals](#globals) - [cvar](#cvar) - [config](#config)
- [trace](#trace) - [fx](#fx) - [input](#input) - [mem](#mem) - [client](#client) - [constants](#constants)
- [Changes from csgo](#changes-from-csgo) - [Limits](#limits)

---

## Quick start

1. Put a `.lua` file in `C:\botox-cs2\lua\` (created on inject; settings > lua > **open folder** opens it).
2. Open the menu, **settings > lua**.
3. Left box: pick the script, press **load**. Its settings show in the right box.
4. Edit the file, press **reload**. Errors show in red under the buttons and in the game console. New files show after **refresh**.

```lua
local enabled = ui.checkbox("hello text", true)

callbacks.register("paint", function()
    if enabled:get() then
        render.text(20, 200, "hello from lua", color(255, 255, 255))
    end
end)
```

| path | what |
| --- | --- |
| `C:\botox-cs2\lua\*.lua` | scripts, listed in the menu (top level only) |
| `C:\botox-cs2\lua\lib\*.lua` | modules for `require("name")` (also `lib\name\init.lua`), never listed as scripts |
| `C:\botox-cs2\lua\images\` | pictures for [`render.load_image`](#renderload_imagefile) |
| `C:\botox-cs2\lua\settings\<script>.json` | saved ui values, keyed by element label |
| `C:\botox-cs2\lua\autoload.txt` | scripts loaded last time, loaded again on inject |

---

## How scripts run

- **One Lua state per script.** Scripts can't see each other's globals. Unload closes the state.
- **Every callback runs on the game's main thread** (the thread that runs `paint`). No locking needed in Lua.
- **The whole standard library is open** (`io`, `os`, `string`, `table`, `math`, `utf8`, `coroutine`, `debug`, `package`).
- **`print(...)`** writes `[script] text` to the game console.
- **Errors:** a script that errors (at load, in a callback, in a button) is unloaded. Its `unload` callback still runs. The error and traceback show in the menu and the console.
- **Settings save themselves.** Every ui element is saved by label to `settings\<script>.json` (1 s after a change, and on unload). Making an element with the same label next load gives back the saved value. Keep labels unique in a script.
- **Reload** = unload + load. Top level code runs again.
- **Eject** runs every `unload` callback, then closes all states. Undo cvar / config changes in `unload`.
- **Colors** are packed integers from [`color(r, g, b, a)`](#colorr-g-b-a).
- **Vectors** are three return values: `local x, y, z = me:origin()`.
- **Addresses** are integers (64 bit).
- **Players are two entities in cs2:** the controller (`CCSPlayerController`, index 1-64, holds name / ping / steam id) and the pawn (`C_CSPlayerPawn`, the body). `entities.local_player()` and `entities.players()` give pawns. The physical getters (`health`, `origin`, `flags`, ...) work on either: a controller reads its pawn.

---

## callbacks

#### `callbacks.register(name, fn)`

Adds `fn` to callback `name`. One name can hold many functions, run in register order.

#### `callbacks.unregister(name, fn)`

Removes `fn` from `name`. Pass the same function value you registered.

| name | args | when |
| --- | --- | --- |
| `paint` | none | every frame. The only place `render.*` works. |
| `pre_prediction` | `cmd` | every user cmd, before botox features and engine prediction. Needs your pawn + controller (in game), dead or alive. **Change buttons here.** |
| `create_move` | `cmd` | every user cmd, after every botox feature and prediction, right before it goes out. Button writes here are too late (see [cmd](#cmd)). |
| `frame_stage` | `stage` | every FrameStageNotify, before the game runs it. Compare with [`stages`](#stages). |
| `game_event` | `event` | every game event the client gets. |
| any event name, e.g. `player_death` | `event` | only that event. |
| `level_init` | none | map loaded. |
| `level_shutdown` | none | map unloading. |
| `draw_model` | `model` | **never fires on cs2** (no model draw hook feeds it yet). Registering is fine. |
| `unload` | none | script unloading (button, error, `client.unload`, eject). |

```lua
callbacks.register("player_hurt", function(e)
    print("hurt for", e:get_int("dmg_health"))
end)
```

---

## ui

Elements live in the right box of settings > lua, in a group named after the script, in creation order. Create them once, at the top level.

All constructors return an [element](#element).

#### `ui.checkbox(label, default)`

`default` = bool, default `false`. `get()` returns bool.

#### `ui.slider_int(label, min, max, default, format)`

`default` = `min` when left out. `format` = printf string, default `"%d"`. `get()` returns integer.

#### `ui.slider_float(label, min, max, default, format)`

`format` default `"%.2f"`. `get()` returns number.

#### `ui.combo(label, items, default)`

`items` = table of strings (not empty). `default` = 1-based index, default `1`. `get()` returns `index, item_name`.

#### `ui.color(label, r, g, b, a)`

Channels 0-255, each default `255`. `get()` returns `r, g, b, a`, so `color(el:get())` gives a draw color.

#### `ui.keybind(label, key, style)`

`key` = Windows virtual key code (`0x12` alt, `0x05` mouse 4, [list](https://learn.microsoft.com/en-us/windows/win32/inputdev/virtual-key-codes)), default `0` (none). `style`: `0` always on, `1` hold (default), `2` toggle. The user can change both in the menu. `get()` returns `active, key, style`. Style 0 is off while the menu is open. Hold / toggle only react with the game window focused and the menu closed. Toggle is polled on `get()`: a press and release between two `get()` calls is missed, so call it every frame.

#### `ui.button(label, fn)`

`fn` runs on the game thread the frame after the click. `fn` optional.

#### `ui.text(label)`

A text line. `get()` returns the text, `set(text)` changes it.

#### `ui.input(label, default)`

Text input, max 255 chars. `get()` returns the string.

### element

#### `element:get()`

Current value, see each constructor.

#### `element:set(...)`

Same shape `get()` returns: `checkbox:set(true)`, `combo:set(2)`, `color:set(255, 0, 0, 255)`, `keybind:set(key, style)`, `text:set("hi")`. Clamped to the element's range. Saved like a menu change.

#### `element:visible(show)`

Hide or show. No argument = just returns the current state. Hidden elements keep their value.

#### `element:label()`

The label string.

```lua
local glow = ui.checkbox("glow", false)
local glow_color = ui.color("glow color", 255, 0, 0)

callbacks.register("paint", function()
    glow_color:visible(glow:get())
end)
```

---

## render

Only inside `paint` (else an error), except where noted. Screen pixels, (0, 0) = top left. Drawn over the game, under the botox menu, the frame after. Every `color` argument defaults to white.

#### `color(r, g, b, a)`

Global. Packs a color, channels 0-255 (clamped), each default `255`. Works anywhere.

#### `render.screen_size()`

`width, height`. Works anywhere.

#### `render.text(x, y, text, color, font, flags, size)`

`font` = [`fonts`](#fonts) value, default `fonts.verdana`. On cs2 every font id draws the menu font; the id only picks the size (see [fonts](#fonts)). `flags` = [`text_flags`](#text_flags), default `text_flags.shadow`. `size` = px, `0` / left out = the font id's size.

#### `render.text_size(text, font, size)`

`width, height` in px.

#### `render.line(x1, y1, x2, y2, color, thickness)`

`thickness` default `1`.

#### `render.rect(x1, y1, x2, y2, color, thickness, rounding)`

Outline. `thickness` default `1`, `rounding` default `0`.

#### `render.rect_filled(x1, y1, x2, y2, color, rounding)`

#### `render.gradient(x1, y1, x2, y2, top_color, bottom_color, rounding)`

Vertical gradient. `rounding` is ignored on cs2 (square corners).

#### `render.circle(x, y, radius, color, segments, thickness)`

`segments` default `32`, `thickness` default `1`.

#### `render.circle_filled(x, y, radius, color, segments)`

#### `render.triangle(x1, y1, x2, y2, x3, y3, color, filled, thickness)`

`filled` default `true`; `false` = outline with `thickness`.

#### `render.poly(points, fill_color, outline_color, thickness)`

`points` = flat table `{ x1, y1, x2, y2, x3, y3, ... }`, 3 to 32 points, convex. `outline_color` left out = no outline.

#### `render.world_to_screen(x, y, z)`

`screen_x, screen_y`, or `nil` when the point is off screen / behind the camera.

#### `render.blur(x1, y1, x2, y2, strength, color, rounding)`

**stub.**

#### `render.load_image(file)`

Works anywhere. `file` = png, jpg, gif or bmp in `C:\botox-cs2\lua\images\` (`"logo.png"`, subfolders: `"icons\\skull.png"`) or a full path (`"D:\\pics\\cat.png"`). Returns an [image](#image), or `nil, error` (no file, other format, over 8192 px a side, file over 32 MB).

Only the header is read here. The picture is decoded the first time it's drawn (a big one can hitch that frame) and then stays in memory until the game closes. Load once (top level, or when the name changes), not every frame. Changed the file on disk? Call `load_image` again.

#### `render.image(image, x, y, w, h, color, rounding)`

Top left corner at `x, y`. `w, h` left out = the file's size. Only `w` (or `h = 0`) = height keeps the aspect, same for only `h`. `color` tints / fades: `color(255, 255, 255, 128)` = half see-through. `rounding` default `0`. Gifs show their first frame only on cs2.

### image

#### `image:size()`

`width, height` in px, the file's own size. Works anywhere.

```lua
local logo = render.load_image("logo.png")

callbacks.register("paint", function()
    if logo then
        render.image(logo, 20, 20, 128)   -- 128 px wide, height keeps the aspect
    end
end)
```

---

## entities

#### `entities.local_player()`

Your pawn, or `nil` when not in game.

#### `entities.get(index)`

Entity at `index`, or `nil`. 1-64 = player controllers.

#### `entities.from_handle(handle)`

Entity from a handle integer (what `m_h*` fields hold), or `nil`.

#### `entities.highest_index()`

Highest entity index in use.

#### `entities.players(include_dead, include_dormant)`

Array of player pawns. Both flags default `false` (alive, not dormant only). Includes you.

#### `entities.by_class(name)`

Array of entities whose schema class is `name`: `"C_CSPlayerPawn"`, `"CCSPlayerController"`, `"C_PlantedC4"`, `"C_SmokeGrenadeProjectile"`. Walks every entity: not every frame.

### entity

An entity value keeps only its index and looks the entity up on every call, so a kept one never dangles: if it's gone the call raises `entity N is gone` (check `is_valid` first when unsure). `==` compares indexes, `tostring` gives `entity(N)`.

#### `entity:index()`
#### `entity:ptr()`

Address of the C++ entity, for `mem.*`.

#### `entity:is_valid()`

`false` when the index has no entity. Never errors.

#### `entity:is_player()`

`true` for a player pawn or controller.

#### `entity:is_alive()`
#### `entity:is_dormant()`
#### `entity:is_enemy()`

Other team than your pawn. `false` for yourself. Team only: deathmatch / `mp_teammates_are_enemies` not checked.

#### `entity:team()`

`2` T, `3` CT, `1` spectator.

#### `entity:health()`
#### `entity:armor()`

`0` when not a player.

#### `entity:flags()`

Bit field, test with [`flags`](#flags): `me:flags() & flags.onground ~= 0`.

#### `entity:move_type()`

`2` walk, `7` noclip, `9` ladder (cs2 numbers).

#### `entity:origin()`

`x, y, z` (abs origin).

#### `entity:velocity()`

`x, y, z` units per second.

#### `entity:eye_position()`

`x, y, z` (origin + view offset). Not a player = its origin.

#### `entity:mins_maxs()`

Collision box relative to origin: `min_x, min_y, min_z, max_x, max_y, max_z`. Nothing back when there's no collision property.

#### `entity:class_name()`

Schema class name, e.g. `"C_CSPlayerPawn"`.

#### `entity:class_id()`

**stub.**

#### `entity:name()`

Player name for players (pawn or controller), `class_name()` otherwise.

#### `entity:weapon()`

Active weapon entity, or `nil`.

#### `entity:weapon_id()`

Item definition index on a weapon / knife / grenade / c4 entity: `7` ak47, `9` awp, `16` m4a4, `61` usp-s ... `-1` for anything else.

#### `entity:bone_position(bone)`

`x, y, z` of bone `0`-`255`. Players only; nothing back for other entities or before bones are built.

#### `entity:hitbox_position(hitbox)`

**stub.**

#### `entity:get_prop(field, type, extra_offset)`

Any schema field by `"Class->m_name"`, with the class that **declares** the field (cs2 has no lookup through parent classes): `"C_BaseEntity->m_iHealth"`, `"C_CSPlayerPawn->m_ArmorValue"`, `"CCSPlayerController->m_iPing"`, `"C_BaseEntity->m_fFlags"`. Unknown field = error. Reads the entity you hold, so controller fields need the controller and pawn fields the pawn. Class / field names: any cs2 schema dump (client.dll + engine2.dll). `type` (default `"int"`):

| type | returns |
| --- | --- |
| `int` | integer (4 bytes) |
| `float` | number |
| `bool` | bool (1 byte) |
| `short` | integer (2 bytes) |
| `byte` | integer (1 byte) |
| `vector` | `x, y, z` |
| `string` | string (inline char array) |
| `handle` | entity or `nil` |

`extra_offset` is added to the address (array elements: `index * size`).

#### `entity:set_prop(field, type, value...)`

Writes it. `vector` takes three numbers. `string` is read only. Your client only: the server keeps its own copy.

#### `entity:get_datafield(name, type)`
#### `entity:set_datafield(name, type, value...)`
#### `entity:animate(path, sequence, cycle)`
#### `entity:set_model_index(index)`

**stubs.** For fields use `get_prop` / `set_prop` (cs2 schema covers prediction fields too).

---

## cmd

The user command in `pre_prediction` / `create_move`. Read and write fields: `cmd.buttons = cmd.buttons | buttons.duck`. Only valid inside its callback (a kept cmd errors later).

| field | type | |
| --- | --- | --- |
| `cmd.command_number` | int | read only |
| `cmd.tick_count` | int | client tick |
| `cmd.pitch` | number | **read only on cs2** (write ignored + one console line) |
| `cmd.yaw` | number | **read only on cs2** |
| `cmd.roll` | number | **read only on cs2** |
| `cmd.forwardmove` | number | -450 .. 450 |
| `cmd.sidemove` | number | -450 .. 450, + = right |
| `cmd.upmove` | number | -450 .. 450 |
| `cmd.buttons` | int | 64 bit field, see [`buttons`](#buttons) |
| `cmd.impulse` | int | |
| `cmd.weaponselect` | int | |
| `cmd.weaponsubtype` | int | always `0`, write ignored |
| `cmd.random_seed` | int | |
| `cmd.mousedx` | int | |
| `cmd.mousedy` | int | |
| `cmd.has_been_predicted` | bool | always `false` |
| `cmd.send_packet` | bool | always `true`, write ignored (no choke on cs2) |
| `cmd.ptr` | int | read only, address of the CUserCmd |

cs2 stores moves as -1 .. 1: botox scales them to the csgo -450 .. 450 range both ways and clamps writes. Writes mark the field as set in the command sent to the server.

**Buttons:** botox copies `cmd.buttons` into the sent command after `pre_prediction` and before `create_move`. So change buttons in `pre_prediction`; a `create_move` button write only shows in later reads of `cmd.buttons`. Moves and the other fields work in both.

Subtick moves are not exposed.

```lua
local key = ui.keybind("crouch on key", 0x43, 1)

callbacks.register("pre_prediction", function(cmd)
    if key:get() then
        cmd.buttons = cmd.buttons | buttons.duck
    end
end)
```

---

## event

Passed to `game_event` and named event callbacks. Only valid inside its callback. Field names: the game's `resource/core.gameevents` / `resource/game.gameevents` (e.g. `player_death`: `userid`, `attacker`, `assister`, `weapon`, `headshot`).

Events are read through the game's event vtable. A slot that doesn't match the live build reads back the default instead of crashing.

#### `event:name()`
#### `event:get_int(key, default)`
#### `event:get_float(key, default)`
#### `event:get_bool(key, default)`
#### `event:get_string(key, default)`
#### `event:get_uint64(key)`
#### `event:get_player(key)`

Reads a player field (default key `"userid"`) and returns that player's pawn, or `nil`.

```lua
callbacks.register("player_death", function(e)
    local victim, attacker = e:get_player("userid"), e:get_player("attacker")
    if attacker and attacker == entities.local_player() then
        print("you killed", victim and victim:name() or "?", "with", e:get_string("weapon"))
    end
end)
```

---

## model

**`draw_model` never fires on cs2**, so scripts never get a model. Kept so csgo scripts load. Fields for when it's wired: `name`, `index`, `entity`, `flags`, `x`, `y`, `z`, `ptr` (read only), `hide`, `color` (write). `model.model` (swap) is ignored and `model:animate` is a **stub**.

---

## engine

#### `engine.in_game()`
#### `engine.connected()`
#### `engine.local_index()`

Your **controller** index (player slot + 1). `entities.get(engine.local_index())` works with every getter.

#### `engine.max_clients()`

`64`.

#### `engine.view_angles()`

Your camera angles `pitch, yaw, roll`.

#### `engine.player_info(index)`

`index` = controller index (1-64). Table `{ name, user_id, steam_id, xuid, friends_id, bot, hltv }`, or `nil`. `user_id` = player slot (`index - 1`), `steam_id` = SteamID64 as a string, `xuid` = same as integer, `bot` = no steam id, `hltv` always `false`.

#### `engine.player_for_user_id(user_id)`

Controller index for a player slot, `0` when none.

#### `engine.latency()`

`outgoing, incoming` in seconds: half your scoreboard ping each.

#### `engine.exec(command)`
#### `engine.map_name()`
#### `engine.level_name()`
#### `engine.set_view_angles(pitch, yaw, roll)`
#### `engine.playing_demo()`
#### `engine.precache_model(path)`
#### `engine.model_sequences(index)`
#### `engine.swap_viewmodel(from_index, to_index, map)`

**stubs.**

---

## globals

cs2 has no shared global vars struct here, so these are rebuilt:

#### `globals.realtime()`

Seconds since inject (high resolution clock).

#### `globals.curtime()`

Your tick base in seconds (`0` when not in game).

#### `globals.frametime()`
#### `globals.absframetime()`

Seconds between the last two `paint` frames (both the same).

#### `globals.tickcount()`

Your tick base.

#### `globals.tickinterval()`

`1 / 64`.

#### `globals.framecount()`

`paint` frames since inject.

#### `globals.maxclients()`

`64`.

---

## cvar

#### `cvar.exists(name)`
#### `cvar.get_int(name)`

`nil` when the cvar doesn't exist (same for `get_float` / `get_string`).

#### `cvar.get_float(name)`
#### `cvar.get_string(name)`

Number cvars come back as text.

#### `cvar.set(name, value)`

`value` = number or bool. Error when the cvar doesn't exist. Raw value write: no min / max clamp, no change callbacks run (so cvars the game only reads on change won't react). String cvars can't be set (one console line, nothing written). Put the old value back in `unload`.

---

## config

Every botox setting by its name in [variables.h](../core/config/variables.h) and the `vars_*.inc` files next to it (`config.list()` prints them all). Reads and writes the live value. Not saved to the config file until you save in the menu.

#### `config.get(name)`

| type | returns |
| --- | --- |
| bool / int / float / string | the value |
| color | `r, g, b, a` (0-255) |
| keybind | `key, style` |
| font | `name, size` |
| bool[] / int[] / float[] / string[] | table (1-based) |
| color[] | table of `{ r, g, b, a }` |

Error for an unknown name.

#### `config.set(name, value...)`

Same shapes as `get`: `config.set("m_accent", 255, 0, 0, 255)`, `config.set("m_menu_key", 0x2D, 1)`. Arrays: pass a table, missing / nil entries stay. A font change is stored but fonts aren't rebuilt from lua.

#### `config.type(name)`

`"bool"`, `"int"`, `"float"`, `"string"`, `"color"`, `"keybind"`, `"font"`, `"bool[]"`, `"int[]"`, `"float[]"`, `"string[]"`, `"color[]"`.

#### `config.reset(name)`

Back to the default.

#### `config.list()`

Table `name -> type` of every variable.

```lua
for name, kind in pairs(config.list()) do
    if name:find("glow") then print(name, kind, config.get(name)) end
end
```

---

## trace

#### `trace.line(sx, sy, sz, ex, ey, ez, mask, skip)`

Ray from start to end. `mask` default [`masks.shot`](#masks). `skip` = entity to ignore, default your pawn. Returns a table:

| field | |
| --- | --- |
| `fraction` | 0..1, 1 = nothing hit |
| `hit` | bool |
| `x`, `y`, `z` | end position |
| `normal_x`, `normal_y`, `normal_z` | surface normal |
| `entity` | entity hit or `nil` |
| `hitgroup`, `hitbox` | on players |
| `contents` | contents bits |
| `surface` | always `""` on cs2 |
| `start_solid`, `all_solid` | bool (both = all solid on cs2) |

#### `trace.hull(sx, sy, sz, ex, ey, ez, min_x, min_y, min_z, max_x, max_y, max_z, mask, skip)`

Same with a box (player standing = `-16, -16, 0, 16, 16, 72`). The cs2 hull layout is not checked against the live game yet: compare with a `trace.line` before trusting it.

#### `trace.point_contents(x, y, z, mask)`

**stub.**

---

## fx

#### `fx.particle(name, x, y, z, pitch, yaw, roll)`
#### `fx.sparks(x, y, z, magnitude, trail)`

**stubs.**

---

## input

#### `input.is_key_down(vk)`

Windows virtual key code held right now. `false` when the game window isn't focused.

#### `input.mouse_pos()`

Cursor `x, y` in game window pixels (screen pixels when the game isn't focused).

#### `input.menu_open()`

Botox menu open.

#### `input.keys_blocked()`

`true` while the menu is open or the game isn't focused. Doesn't see chat / console typing on cs2.

---

## mem

Raw memory, 64 bit. Every read and write is crash guarded: a bad address raises a Lua error instead of crashing. Writes to read only / code pages unprotect, write and restore on their own.

#### `mem.module(name)`

Base address of a loaded dll (`"client.dll"`), or `nil`.

#### `mem.find_pattern(module, pattern)`

IDA style pattern in the module, `?` = any byte: `"48 8B 05 ? ? ? ? 48 85 C0"`. Address or `nil`.

#### `mem.interface(module, name)`

`CreateInterface` lookup by module + version string, or `nil`.

#### `mem.export(module, name)`

`GetProcAddress`.

#### `mem.interfaces()`

Table of the interfaces botox holds: `schema_system`, `engine_client`, `input_system`, `convar`, `csgo_input`, `entity_system`. Missing ones are `nil`.

#### `mem.netvar(name)`

Schema field offset by `"Class->m_name"` (declaring class), `0` when unknown.

#### `mem.read_i8(address)`
#### `mem.read_u8(address)`
#### `mem.read_i16(address)`
#### `mem.read_u16(address)`
#### `mem.read_i32(address)`
#### `mem.read_u32(address)`
#### `mem.read_i64(address)`
#### `mem.read_float(address)`
#### `mem.read_double(address)`
#### `mem.read_ptr(address)`

8 bytes.

#### `mem.read_string(address, max)`

Up to the first zero byte, at most `max` (default 256) bytes.

#### `mem.read_bytes(address, count)`

Lua string of raw bytes (`string.byte` / `string.unpack` to decode). Max 1 MB.

#### `mem.write_i8(address, value)`
#### `mem.write_u8(address, value)`
#### `mem.write_i16(address, value)`
#### `mem.write_u16(address, value)`
#### `mem.write_i32(address, value)`
#### `mem.write_u32(address, value)`
#### `mem.write_i64(address, value)`
#### `mem.write_float(address, value)`
#### `mem.write_double(address, value)`
#### `mem.write_ptr(address, value)`
#### `mem.write_string(address, text)`

Writes the text plus a zero byte.

#### `mem.write_bytes(address, bytes)`

Writes a Lua string of raw bytes (`"\x90\x90"`, or build with `string.pack`).

#### `mem.vfunc(object, index)`

Address of virtual function `index` of `object` (reads its vtable).

#### `mem.call(address, convention, args...)`

Calls native code with the x64 convention. `convention` = `"cdecl"`, `"stdcall"`, `"thiscall"` or `"fastcall"`: x64 has one convention, so it only checks you passed `this` first (`thiscall`, 1 arg) or two leading args (`fastcall`). Up to 14 args, in order: integers / addresses, bools (0/1), nil (0), strings (pointer to the Lua string, valid during the call). Returns `rax` as an integer. **No floats** either way: x64 passes them in xmm registers, which `mem.call` never fills (`mem.f2i` does not help). A crash inside raises a Lua error, but the game may be left broken.

```lua
-- engine IsInGame, same pattern botox uses ( valve/interfaces/engine_client.h )
local is_in_game = mem.find_pattern("engine2.dll", "48 8B 05 ? ? ? ? 48 85 C0 74 ? 80 B8 ? ? ? ? ? 75 ? 83 B8 ? ? ? ? ? 7C")
local engine_client = mem.interfaces().engine_client
if is_in_game and engine_client then
    print((mem.call(is_in_game, "thiscall", engine_client) & 0xFF) ~= 0)
end
```

#### `mem.alloc(size)`

Zeroed block (1 byte to 64 MB), address back. Freed on unload if you don't.

#### `mem.free(address)`

Only blocks from `mem.alloc`.

#### `mem.protect(address, size, protection)`

`VirtualProtect`, returns the old protection or `nil`. (`0x40` = PAGE_EXECUTE_READWRITE.)

#### `mem.f2i(number)`

Float bits as an integer.

#### `mem.i2f(integer)`

Integer bits as a float.

---

## client

#### `client.log(text)`

`[script] text` to the game console (same as `print` with one string).

#### `client.name()`

This script's name (file name without `.lua`).

#### `client.folder()`

`C:\botox-cs2\lua`.

#### `client.unload()`

Unloads this script next frame (its `unload` callback runs).

#### `client.chat(text)`

**stub.**

---

## constants

### buttons

For `cmd.buttons`. `buttons.walk` and `buttons.bullrush` are `0` (no cs2 bit). `buttons.speed` = sprint (walk key).

| name | name | name |
| --- | --- | --- |
| `buttons.attack` | `buttons.jump` | `buttons.duck` |
| `buttons.forward` | `buttons.back` | `buttons.use` |
| `buttons.left` | `buttons.right` | `buttons.moveleft` |
| `buttons.moveright` | `buttons.attack2` | `buttons.reload` |
| `buttons.score` | `buttons.speed` | `buttons.walk` |
| `buttons.zoom` | `buttons.bullrush` | `buttons.lookatweapon` |

### flags

For `entity:flags()`.

| name | name | name |
| --- | --- | --- |
| `flags.onground` | `flags.ducking` | `flags.animducking` |
| `flags.waterjump` | `flags.frozen` | `flags.inwater` |
| `flags.fakeclient` | `flags.godmode` | `flags.partialground` |

### stages

For `frame_stage`. Same numbers as csgo (0 to 6).

| name |
| --- |
| `stages.start` |
| `stages.net_update_start` |
| `stages.net_update_postdataupdate_start` |
| `stages.net_update_postdataupdate_end` |
| `stages.net_update_end` |
| `stages.render_start` |
| `stages.render_end` |

### fonts

For `render.text` / `render.text_size`. cs2 draws every id with the menu font; the id picks the size.

| name | size |
| --- | --- |
| `fonts.verdana` | 12 px, default |
| `fonts.verdana_bold` | 12 px |
| `fonts.tahoma` | 12 px |
| `fonts.tahoma_bold` | 12 px |
| `fonts.icons` | 12 px (no icon glyphs) |
| `fonts.indicator` | 29 px |
| `fonts.weapon_icons` | 24 px (no icon glyphs) |
| `fonts.custom_indicator` | the font's own size |
| `fonts.custom_esp` | the font's own size |
| `fonts.custom_net_graph` | the font's own size |

### text_flags

| name | |
| --- | --- |
| `text_flags.none` | |
| `text_flags.shadow` | 1 px drop shadow, default |
| `text_flags.outline` | 1 px outline |

### masks

For `trace.*`.

| name | |
| --- | --- |
| `masks.all` | everything |
| `masks.solid` | world + props + players |
| `masks.playersolid` | what blocks player movement |
| `masks.shot` | what bullets hit, default |

---

## Changes from csgo

For porting csgo scripts:

| csgo | cs2 |
| --- | --- |
| folder `C:\botox\lua` | `C:\botox-cs2\lua` |
| one player entity | pawn + controller, getters accept either |
| netvar names `"CBasePlayer->m_iHealth"` | schema names, declaring class only: `"C_BaseEntity->m_iHealth"` |
| class names `"CCSPlayer"` | `"C_CSPlayerPawn"`, `"CCSPlayerController"`, `"C_PlantedC4"` |
| `cmd.pitch / yaw / roll` writable | read only |
| `cmd.send_packet` chokes | always `true`, no effect |
| button writes in `create_move` | write them in `pre_prediction` |
| `draw_model` + `model.*` | never fires |
| `mem.call` x86 conventions, `eax` | x64, `rax`, no floats, 14 args |
| `mem.read_ptr` 4 bytes | 8 bytes |
| `mem.interfaces()` 36 entries | 6 entries |
| `move_type` noclip `8` | `7` |
| `keys_blocked` sees chat | menu + focus only |
| `render.blur`, `client.chat`, `fx.*`, `engine.exec` and other stubs | `nil` + console line |
| gif animates | first frame |

---

## Limits

- `render.*` only in `paint`. Draws queue on the game thread and show the next frame.
- No own imgui widgets outside `ui.*`.
- `mem.call` passes integers and returns `rax` only.
- `set_prop` / `config.set` / `cvar.set` change your client. Server owned values (health, position) snap back.
- An endless loop freezes the game. Scripts are never timed out.
- Images stay in memory until the game closes, even after unload.
