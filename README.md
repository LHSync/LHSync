# LHSync

LHSync moves lighthouse-tracked trackers and controllers into the tracking space of a camera-tracked headset. A
program on the headset (the headset part) reports the light spots its tracking cameras see; the SteamVR driver on the
PC finds the base stations among them and aligns lighthouse space to the headset.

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
| Lighthouse-tracked headsets | not supported: LHSync stays off |

## Requirements

- Windows 10 or 11, x64, with SteamVR started once.
- A headset of the table above. Quest: Magisk, and adb over USB or the network for the install.
- PC and headset on one network.
- At least 2 base stations.

## Install

1. Run `LHSync-Setup.exe` with SteamVR closed. It installs to `%LOCALAPPDATA%\Programs\LHSync` without
   administrator rights and registers the driver with SteamVR.
2. On the app's **Modules** tab, install the headset part on the headset.
3. Start SteamVR and look at each base station.

### Steam Frame: install script

In the headset's terminal, as its user:

```sh
curl -fsSL https://github.com/LHSync/LHSync/releases/latest/download/LHSync-frame-install.sh | bash
```

**Update** on the Modules tab installs the latest release on a connected Steam Frame. SteamVR on the headset loads it
when it restarts.

## States

| State | What to do |
|---|---|
| **Looking for the headset** | Wake the headset; put PC and headset on one network. |
| **No camera frames** | Put the headset on. |
| **No base stations** | Switch on a lighthouse tracker or controller. |
| **Finding the base stations** | Look at each base station and move around. |
| **Aligned** | Nothing. |

**Realign** drops the alignment and searches again. **Save report** on the Status tab writes the last 10 minutes,
the log and the settings to a zip file in `%LOCALAPPDATA%\LHSync\reports`.

## Network

LHSync uses UDP 47281 (discovery) and TCP 47280 (link) on the local network, and one update check to GitHub per start
(switchable in Settings). The Steam Frame's headset part contacts GitHub only on **Update**. It sends no
telemetry.

## Uninstall

Uninstall `LHSync` in Installed apps. On a Quest, remove the module `lhsync` in Magisk.

## Building

[docs/building.md](docs/building.md). Writing a headset part: [docs/headset-part.md](docs/headset-part.md).

## License

MIT, copyright 2026 CreoleVR: [LICENSE](LICENSE). Third-party components: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
