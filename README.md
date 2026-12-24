# LHSync for PICO 4

Use Lighthouse trackers with a PICO 4 in SteamVR. LHSync aligns the two tracking spaces over Wi-Fi using headset cameras, gyroscope data and a tracker mounted on the right controller.

**[Download v0.2.0 pre-release](https://github.com/SleepySle/LHSync_Pico_4/releases/tag/pico4-v0.2.0)** · [Russian troubleshooting guide](PICO-SUPPORT.md)

## Tested setup

- PICO 4 (A8110), PICO OS 5.13.8, root and Magisk. PICO 4 Pro and Ultra compatibility still needs hardware testing.
- Windows x64, SteamVR, PICO Connect and OpenHouse with three Lighthouse 1.0 base stations.
- A trusted local network shared by the PC and headset, plus a USB cable for initial setup.

## Get started

1. Close SteamVR and disable other playspace alignment tools. Run **LHSync-PICO-0.2.0.exe** and install the PC driver on the Install tab.
2. Connect the headset by USB and authorize USB debugging. Install the Wi-Fi module from the same tab and grant ADB root access in Magisk. The module starts at boot.
3. Disconnect USB, start PICO Connect and SteamVR, then turn on the trackers. Secure one tracker firmly to the right controller and keep it there.
4. Leave automatic mode on. Move the controller in several directions and rotate your wrist around different axes for 15–20 seconds. LHSync looks for one matching tracker. You can skip the manual calibration wizard.

## Check alignment

If the pair is missing, check that SteamVR sees the right controller and its tracker. Repeat the wrist movements. The LHSync log records a successful match as `pico.hand_lock`. Use **LHSync-Diagnostics.exe** to collect a local support ZIP. Review it before sharing.

This is experimental software. A test with stationary feet showed less than 6 mm of movement during head turns and bends. After leg lifts, several trackers shifted vertically together by about 2 cm. These measurements describe stability on one setup. Absolute foot accuracy across the room remains unverified.

## Build

The PICO package uses its own release number. The underlying LHSync runtime retains its upstream VERSION. Build the Windows targets with CMake and Visual Studio x64, then follow [the headset build script](headsets/pico4/device/build.ps1) to produce p4reader and p4daemon in build/pico4. Packaging requires Python with PyInstaller, NumPy and openvr, plus the extracted LHSync-PICO4 2.0.0 base package containing Headset and lhsync.

```powershell
cmake --preset windows
cmake --build --preset windows --parallel 5
ctest --preset windows -R steamvr
python tools/build_assistant.py path/to/LHSync-PICO4
python -m unittest discover -s tools -p "test_*.py"
```

See [LICENSE](LICENSE) and [third-party notices](THIRD_PARTY_NOTICES.md).
