# Errors

## When the game loads

The Candela compiler checks the game before it runs: syntax, types, attributes and their arguments. Drift then checks the systems and stops with one of these. [`drift check`](cli.md#drift-check) and the editor report all of them, and the warnings below, without running the game.

| Error | Meaning |
|-------|---------|
| `drift_unknown_parameter` | A system or condition parameter's type is not a row, query row, tuple list, lookup, resource, state, message, collision, `Commands` or engine resource, or a row holds something that is not a component or `Entity` |
| `drift_loose_components` | A system takes components or an `Entity` as separate parameters. A system that runs once per entity takes them as one row; the message shows the tuple to write and the `let` that takes it apart |
| `drift_two_rows` | A system takes two rows. It runs once per entity of one row; read the others with a list such as `(Entity, Enemy)[]` |
| `drift_row_and_event` | A system takes a row and a single collision or message. It runs once per entity or once per event, not both; take the events as a list or read the entity with a `Lookup` |
| `drift_two_events` | A system takes two single collisions or messages. It runs once per event of one; take the other as a list |
| `drift_unknown_condition` | `run_if:` names a function Drift cannot find |
| `drift_condition_parameter` | A condition takes something other than resources, engine resources and queries |
| `drift_order_cycle` | `after:` and `before:` make a loop; the message lists the systems in it |

These only warn; the game runs without what they name:

| Warning | Meaning |
|---------|---------|
| `drift_settings_without_defaults` | A `@settings` struct cannot be built from its defaults, so its `drift.toml` section is never read: a field has no default or a default does not compile |
| `drift_settings_not_in_scope` | A `@settings` struct the entry cannot name, because it is imported only through a namespace (`import "tuning.cdl" as tuning;`) or not imported by the entry. It is never built and its section is never read. Import it by name in the entry, as `import "tuning.cdl" { Tuning };`. The warning lists the systems that take it, which do not run |
| `drift_resource_not_in_scope` | A `@resource` struct the entry cannot name, for the same reason. It is never built from its defaults, and a system that takes it does not run until `cmd.insert_resource` adds it |
| `drift_system_not_in_game` | A game file marks a function `@system`, but no file the entry imports brings it in, so it never runs. Import the file from the entry |
| `drift_bad_setting` | A `drift.toml` value does not fit its key, such as `gravity = 900` for a pair `[0, 900]`, an empty input binding `""`, or text for a number in a `@settings` section; the key keeps its default. Also a `[render] backend` that is no renderer |
| `drift_unknown_setting` | A `@settings` section has a key its struct has no field for |

Each error and warning names its file, line and column, shows that line with a caret under the place, and lists every compile error in the game, not only the first. On the desktop they print in the terminal; in the browser they are in the developer console, and a page that cannot start shows them. An error inside a function whose parameters have no types also names the call that gave them their types.

## While the game runs

An error a system raises and does not catch stops that system: the changes it made in that call are dropped, its commands are not applied, and the log shows the error at the line of the game's code it came from, with that line. An error raised inside the `drift` module, such as a missing file in `texture(...)`, is placed at the game's call and notes where it was raised. The system stays off for the rest of the run, or until its code changes; the other systems keep running. The page shows a banner listing the systems that are off and why, and the [debug overlay](../guides/debugging.md#the-debug-overlay-in-every-build) lists them too. A system that takes a resource nothing has inserted does not run until one is; the log warns once, then notes it at most every ten seconds.

Engine calls raise errors you can catch with `try` and `catch e`. The text of the error starts with its kind and goes on with what failed, such as `drift_load_failed: assets/level2.tmj`:

| Kind | Raised by |
|------|-----------|
| `drift_load_failed` | A map, a music track, a data file or an image file that does not exist or does not load (a data file also when it is not valid JSON, TOML or CSV), an image read back from a texture that is not a render target, and a sprite sheet cut from a texture with no pixels or with a frame size of 0 |
| `drift_save_failed` | Save data or an image that cannot be written, such as when the browser refuses storage |
| `drift_no_such_layer` | `Map.layer` with a name the map does not have |
| `drift_bad_data` | `parse_json` of text that is not JSON |
| `drift_bad_color` | `hex` of text that is not a color |
| `drift_bad_clip` | `clip` with no frames, a frame outside the sheet, a duration list whose length is neither 1 nor the number of frames, or a sheet not made by `assets.spritesheet` or `assets.aseprite` |
| `host_fn_error` | An image or sound file that `texture` or `sound` cannot load |

```rust
try {
    let map = assets.tilemap(level_path);
    cmd.spawn([at(0.0, 0.0), Tilemap { map: map, .. }]);
} catch e {
    if e.starts_with("drift_load_failed") {
        warn("no level at " + level_path);
    }
}
```

Because the text goes on past the kind, `catch "drift_load_failed"` with a quoted kind does not match these errors; catch them with a name and test the start.

`texture(path)` and `sound(path)` are the exception: a missing file reaches your code as the bare text `host_fn_error`, without the kind or the path (the log has both: `setup raised host_fn_error: Host function drift::texture_load failed: drift_load_failed: assets/ship.png`). Catch them with `catch e` and do not test the text.

A file that a resource's field default loads, such as `ship: Texture = texture("assets/ship.png")`, is loaded when the game starts, and an error there stops the game before the first frame.

## Names that do not exist

A name written as text, such as a system name or an input action, cannot be checked by the compiler. Drift checks it when it is used and raises an error that names what is wrong and lists what there is, instead of quietly doing nothing:

| Kind | Raised by |
|------|-----------|
| `drift_unknown_system` | `Systems.enable`, `disable` or `enabled` with a name that is not one of the game's systems; the message lists them |
| `drift_unknown_action` | Reading an input action the game never declared in `[input]` or with an `Input.bind` method; the message lists the actions. `drift check` reports a quoted name that is neither |
| `drift_missing_asset` | Reported by `drift check`: a quoted path passed to `texture`, `sound`, `music`, `read_text`, `load_data` or an `Assets` method that loads a file (`image`, `font`, `shader`, `aseprite`, `tilemap`, `ldtk_level`, `scene`) names no file in the game folder. A shader's name counts when files of that name with an extension exist |
| `drift_unknown_clip` | `Animator.play` or `play_once` with a name the animator has no clip for, and `Spritesheet.clip` with a tag the Aseprite file does not have; the message lists the names there are. An unknown name written into `Animator.play` logs the same error |
| `drift_not_a_resource` | `resource_field<T>`, `bind_text<T>`, `bind_counter<T>` or `Debug.watch<T>` with a type that is not a `@resource` or `@settings` struct; the message says what the type is |
| `drift_no_such_field` | The same with a field the resource does not have; the message lists its fields |

These are mistakes in the game rather than failures to recover from, so they stop the system that made them, and the log shows the message.

## Names that changed

Names that read as one thing and did another were renamed, and an old name is now a compile error naming the function or field. The new names:

| Old | New |
|-----|-----|
| `debug.watch("Game.score")` | `debug.watch<Game>("score")` |
| `bind("Game.score", "{}")` | `bind_text<Game>("score", "{}")` |
| `bind_counter("Game.score", "{}", 200.0)` | `bind_counter<Game>("score", "{}", 200.0)` |
| `Bind { path: "Game.score" }`, `ClockBind { path: ... }` | `Bind { source: resource_field<Game>("score") }`, `ClockBind { source: ... }` |
| `Bar { path, max_path }` | `Bar { value_from, max_from }`, each a `resource_field<Game>("hp")` |
| `IconRow { path }` | `IconRow { count_from }` |
| `resource_number(path)`, `resource_string(path)` | `resource_field<Game>("score").number()`, `.text()` |
| `clock(seconds, false)`, `clock(seconds, true)` | `format_clock(seconds)`, `format_clock_tenths(seconds)` |
| `fill(pattern, values)` | `format_named(pattern, values)` |
| `to_world(e, p)`, `to_local(e, p)` | `local_to_world(e, p)`, `world_to_local(e, p)` |
| `input.mouse_position()` | `input.mouse_screen()` |
| `map.fill(layer, grid, tiles, at)` | `map.write_grid(layer, grid, tiles, at)` |
| `map.world_to_tile(pos, layer)`, `map.tile_to_world(cell, layer)` | `map.world_to_tile(layer, pos)`, `map.tile_to_world(layer, cell)` |
| `CaveOptions { fill }` | `CaveOptions { wall_chance }` |
| `find_path(..., true)`, `flow_field(..., false)` | `find_path(..., Moves::EightWay)`, `flow_field(..., Moves::FourWay)` |
| `draw.polyline(points, c, w, true)` | `draw.polygon_lines(points, c, w)`; `polyline` no longer takes the flag |
| `img.gradient(a, b, false)`, `img.gradient(a, b, true)` | `img.horizontal_gradient(a, b)`, `img.vertical_gradient(a, b)` |
| `draw.nine_slice(..., rect(8.0, 8.0, 8.0, 8.0), c)`, `NineSlice { border: Rect }` | `edges(8.0)`, or `Edges { left, top, right, bottom }` |
| `effects.restart(emitter)` | `effects.restart_particles(emitter)` |
| `timer.fraction()`, `cooldown.fraction()` | `timer.progress()`, `cooldown.remaining_fraction()` |
| `flash(cmd, e, f)` (drift/gameplay) | `flash_entity(cmd, e, f)` |
| `quests.in_state(s)` (drift/rpg) | `quests.with_state(s)` |
| `Typewriter { speed }` (drift/ui) | `Typewriter { chars_per_second }` |
| `Sprite { anchor }`, `Rectangle { anchor }` | `Sprite { pivot }`, `Rectangle { pivot }`; `anchor` now names only the `drift/ui` `Anchor` and a `Joint`'s attach points |
| `Text { wrap }` | `Text { wrap_width }` |
| `MapObject.anchor` | `MapObject.position` |
