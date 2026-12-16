# Headset parts

A headset part runs on the headset, reads the tracking cameras and serves the link below. A headset module is a
folder with a `headset.json` and the headset part's file: built in under `headsets/<id>/`, or added without building
LHSync in `%LOCALAPPDATA%\LHSync\modules\<id>\`.

## headset.json

```json
{ "id": "example",
  "version": "0.3.1",
  "models": [ { "name": "Example One", "codenames": ["exone"], "hmd_names": ["exampleone"] } ],
  "install": { "method": "adb_root_module", "file": "example-part.zip", "module_id": "example_part" } }
```

| Field | Content |
|---|---|
| `id` | the folder's name, `[a-z][a-z0-9_]*` |
| `version` | the headset part's version, as it reports it in `part=` |
| `models[].name` | model name, as the hello reports it |
| `models[].codenames` | prefixes of the headset's `ro.product.device` |
| `models[].hmd_names` | optional: texts in SteamVR's headset strings that name the model |
| `install.method` | `adb_root_module` (a Magisk module installed over adb) or `ssh_script` |
| `install.file` | the headset part's file in the folder |
| `install.module_id` | `adb_root_module`: the Magisk module's id |
| `install.script` | `ssh_script`: the install script's path inside the unpacked file |

A built-in module also has `headsets/<id>/rig.cpp` when its calibration has its own format. A headset part that sends
its calibration as `"kind": "lhsync_rig"` (`core/rig/parse_lhsync.cpp`) needs no PC code.

## Link

Text lines ended by `\n`; fields after the fixed ones are `key=value`; unknown keys and lines are ignored.

| Direction | Line |
|---|---|
| PC → UDP 47281 (broadcast) | `QLHS?` |
| headset → PC | `QLHS 1 <serial> <tcp port> <model> <idle\|capturing> part=<version> peers=<addresses>` |
| PC → TCP 47280 | connect; the headset accepts addresses on its own subnets, up to 4 PCs |
| headset → PC | `H QuestLHSync 1 serial=<serial> model=<model> fw=<firmware> module=v<version> part=<version> codename=<codename> [update=1]` |
| headset → PC | `C <len> <name>`, then `<len>` bytes of camera calibration; again when the cameras the headset part reads change (the newest one applies) |
| headset → PC | `F <cam> <seq> <t_us> <mean10> <nblobs> [<x10> <y10> <npx> <peak>]...` per camera frame |
| headset → PC | `T <stats>`, `I <info>`, `W <warning>`, `E [<code>] <error>` |
| PC → headset | `P <seq> <pc_ns>` every 0.25 s |
| headset → PC | `Q <seq> <pc_ns> <mono_ns>` |
| PC → headset | `R update`, to a headset part whose hello says `update=1`: update to the latest release |
| headset → PC | `I update: <text>` per line of the update, `W update failed: <text>` when it fails |

`F` fields: camera id, frame counter, frame time (µs, `CLOCK_MONOTONIC`), mean brightness × 10, spot count, then per
spot its centre (px × 10), pixel count and peak value. The camera reader runs while a PC is connected and stops 5 s
after the last one leaves.
