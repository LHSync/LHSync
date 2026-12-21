# LHSync

LHSync moves lighthouse-tracked trackers and controllers into the tracking space of a camera-tracked headset. A
program on the headset (the headset part) reports the light spots its tracking cameras see; the SteamVR driver on the
PC finds the base stations among them and aligns lighthouse space to the headset.

## Install

### Windows

1. Run `LHSync-Setup.exe` with SteamVR closed. It installs to `%LOCALAPPDATA%\Programs\LHSync` without
   administrator rights and registers the driver with SteamVR.
2. On the app's **Modules** tab, install the headset part on the headset.
3. Start SteamVR and look at each base station.

### Linux

1. Run `LHSync-x86_64.AppImage`.
2. On the **Modules** tab, install the **SteamVR driver**, or turn on **Run with WiVRn and Monado**
   ([Monado and WiVRn](#monado-and-wivrn)). The two rows are there once SteamVR has started once, or while WiVRn or
   Monado is the active OpenXR runtime.
3. Install the headset part on the headset from the same tab.

### Steam Frame: install script

In the headset's terminal, as its user:

```sh
curl -fsSL https://github.com/LHSync/LHSync/releases/latest/download/LHSync-frame-install.sh | bash
```

**Update** on the Modules tab installs the latest release on a connected Steam Frame. SteamVR on the headset loads it
when it restarts.

## Requirements

- Windows 10 or 11, x64, or Linux, x86_64. SteamVR started once; with Monado or WiVRn, SteamVR installed.
- A headset from the table below. Quest: Magisk, and adb over USB or the network for the install.
- PC and headset on one network.
- At least 2 base stations.

## Support

`supported`: run with this PC part. `not tested`: code and unit tests only.

| Headset | Install | Status |
|---|---|---|
| Steam Frame | Modules tab, over SSH; on the headset, `LHSync-frame-installer.flatpak` or the install script | supported |
| Galaxy XR | headset part of `questlhsync-galaxy-xr` | not tested |
| Quest Pro | Modules tab, over USB or network adb (Magisk) | supported |
| Quest 3 | Modules tab, over USB or network adb (Magisk) | not tested |
| Quest 3S | Modules tab, over USB or network adb (Magisk) | not tested |
| Quest 2 | Modules tab, over USB or network adb (Magisk) | not tested |

| Part | Status |
|---|---|
| SteamVR on Windows 11, x64 | supported |
| SteamVR on Windows 10, x64 | not tested |
| SteamVR, Monado and WiVRn on Linux, x86_64 | not tested |
| 2.0 base stations | supported |
| 1.0 base stations | not tested |
| Base stations from the OpenHouse room | supported |
| Level from tracker accelerometers: Valve receivers, OpenHouse Doorman dongle | supported |
| Level from tracker accelerometers with Monado or WiVRn: Valve's driver, openhouse | not tested |
| Controller relay to the Steam Frame | not tested |
| Lighthouse-tracked headsets | not supported: LHSync stays off |

## Monado and WiVRn

LHSync starts with the base station driver and quits 30 seconds after the VR runtime is gone. Set it up once:

1. Install SteamVR. It doesn't have to run.
2. Turn on **Run with WiVRn and Monado** in LHSync.
3. Log out and in: the session reads `STEAMVR_PATH` at login.
4. In WiVRn, turn on the SteamVR Lighthouse driver.

WiVRn and Monado both load the base station driver from SteamVR's folder, or from the folder in `STEAMVR_PATH`. LHSync
sets `STEAMVR_PATH` to its own folder, `~/.local/share/LHSync/steamvr`. Everything in there links to SteamVR except the
base station driver. LHSync's version of that file starts LHSync and then loads the driver you have installed.
SteamVR's own files don't change.

Turn the setting off before you delete LHSync by hand. WiVRn's Flatpak has no SteamVR Lighthouse support.

Both base station drivers work:

- **Valve's driver** needs Valve's receivers. LHSync's driver file notes which receiver each device is on. The devices'
  calibration comes from SteamVR's config folder.
- **openhouse** reports each device's receiver through its local telemetry (`LH_TELEMETRY_PORT`, 36840). The
  calibration comes from SteamVR's config folder, or from `~/.config/lh/preinit/<serial>.json`, where `lhtool configs`
  puts it. Without a calibration LHSync still aligns, but it can't level from the accelerometers.

## States

| State | What to do |
|---|---|
| **Looking for the headset** | Wake the headset; put PC and headset on one network. |
| **No camera frames** | Put the headset on. |
| **No base stations** | Switch on a lighthouse tracker or controller. |
| **Finding the base stations** | Look at each base station and move around. |
| **Aligned** | Nothing. |

**Realign** drops the alignment and searches again. **Save report** on the Status tab writes the last 10 minutes,
the log and the settings to a zip file in `%LOCALAPPDATA%\LHSync\reports` (Linux: `~/.local/share/LHSync/reports`).

## Controller relay

Off by default. On a Steam Frame it shows the PC's lighthouse controllers that report a hand (Index controllers) in the
SteamVR on the headset: they point at its dashboard, click, scroll and open it with the system button.

1. On the **Settings** tab, switch on **Use lighthouse controllers in the headset's dashboard**. The row is there
   while a Steam Frame with this version's headset part is connected.
2. On the **Modules** tab, run **Install over SSH**. It stores this PC's relay key on the headset.
3. Restart SteamVR on the PC.

The headset takes controllers only from the PC whose relay key it holds. The lines are not encrypted. The key stays
on the headset until `~/.local/share/lhsync/relay.key` is deleted or the headset part is uninstalled.

## Network

LHSync uses UDP 47281 (discovery) and TCP 47280 (link) on the local network, and one update check to GitHub per start
(switchable in Settings). The Steam Frame's headset part contacts GitHub only on **Update**. It sends no
telemetry.

## Uninstall

Windows: uninstall `LHSync` in Installed apps. Linux: on the **Modules** tab, uninstall the SteamVR driver and turn
off **Run with WiVRn and Monado**, then delete the AppImage. On a Quest, remove the module `lhsync` in Magisk. On a
Steam Frame, run `sh ~/.local/share/lhsync/uninstall.sh`.

## Building

[docs/building.md](docs/building.md). Writing a headset part: [docs/headset-part.md](docs/headset-part.md).

## License

MIT, copyright 2026 CreoleVR: [LICENSE](LICENSE). Third-party components: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
