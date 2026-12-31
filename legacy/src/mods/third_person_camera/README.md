# third_person_camera

**Produces:** `third_person_camera.dll` -> `mods\`

Adds an in-game toggle between the game's authored 1999 camera (high-angle overhead follow regions
and room-fixed corner cameras) and a behind-the-back third-person perspective, mapped by default to
the controller's **Select** (`Back` / `View`) button.

## How it works

* Chains onto `bapview_updateCam` (`0x00418544`), preserving `framerate_fix`'s substep anchor
  interpolation and `enhanced_input`'s mouse look, per-frame `view_lead`, pad stick steering, and
  optional `FreeLook` / `CameraFollow`.
* During active gameplay (`player->moduleState == 1`, `gOver == 0`, no cinematic input lock, and no
  load snap), third-person mode overrides both overhead follow regions and floor-polygon fixed room
  cameras with a behind-the-back camera (`Distance=2.50`, `Height=1.85`, `Pitch=-12.0` degrees).
* Casts a world collision ray (`bapmap_raycastLine`, `0x0040D933`) from a pivot on the camera's
  optical centerline inside the player's upper chest out to the desired eye position, pulling the
  camera forward immediately when a wall or low ceiling is behind the player and easing smoothly
  back out when the obstruction clears.
* Automatically yields to scripted cutscenes, dialogue cameras, and death cameras, and restores the
  authored floor camera cleanly in a single frame via `snap_countdown` when toggled off.

## Configuration: `[third_person_camera]`

| Key | Default | Description |
|---|---|---|
| `Enabled` | `1` | `0` disables the DLL at startup without touching the host image |
| `StartActive` | `0` | `0` starts in the default perspective; `1` starts in third-person |
| `ToggleButton` | `Select` | Controller button or chord (`Select`, `Back`, `View`, `LS RS`, or `none`), polled on `[controller_input] ControllerIndex` |
| `ToggleKey` | `0` | Optional Windows virtual key code (e.g. `86` for `V`); `0` disables keyboard toggle |
| `Distance` | `2.50` | Horizontal distance behind the player in metres (`0.5` to `10.0`) |
| `Height` | `1.85` | Camera eye height above the player's feet in metres (`0.5` to `5.0`) |
| `ShoulderOffset` | `0.00` | Lateral over-the-shoulder offset in metres (`-2.0` to `2.0`) |
| `Pitch` | `-12.0` | Vertical pitch in degrees (`-65.0` looking down to `45.0` looking up) |
| `WallCollision` | `1` | `1` pulls the eye in front of walls and ceilings using the engine's world raycast |
| `WallMargin` | `0.22` | Clearance kept between a hit wall and the camera eye in metres (`0.05` to `1.0`) |
| `MinDistance` | `0.45` | Preferred minimum eye distance when room permits (`0.10` to `2.0`) |

> **Note on `dev_overlay`:** `[dev_overlay] PadOpenButtons` defaults to `View` (the same XInput bit
> as `Select` / `Back`). Set `PadOpenButtons=none` (or a chord such as `LS RS`) under
> `[dev_overlay]` in `engine_fixes.ini` so pressing Select toggles the perspective without opening
> the developer panel.
