# LHSync for PICO 4

Wirelessly align Lighthouse trackers with PICO 4 in SteamVR. Connect the headset via USB for initial setup. Once installed, the headset service starts at boot through Magisk.

## Requirements

- **PICO 4 A8110 running PICO OS 5.13.8, with root access and Magisk installed.** The headset camera service requires root.
- A 64-bit Windows PC, SteamVR, and a VR streaming app that connects the headset to SteamVR. Connect the PC and headset to the same local network.
- Three Lighthouse base stations. For calibration, you also need two Lighthouse trackers that can be rigidly attached to the PICO controllers.

## Installation

1. Download the ZIP from [Releases](https://github.com/SleepySle/LHSync_Pico_4/releases) and extract it.
2. Close SteamVR and disable other playspace alignment tools. Run the top-level Install.cmd to register the LHSync driver. If an older LHSync driver is registered, run its Uninstall.cmd first.
3. Connect the headset via USB, enable USB debugging, and authorize the PC on the headset. Run Headset/Install.cmd and grant root access to ADB in Magisk. Wait for the message Wi-Fi autostart installed.
4. Disconnect USB and connect the headset to SteamVR over Wi-Fi using your VR streaming app. LHSync.exe is in lhsync/bin/win64. If discovery fails, enter the headset's local IP address in LHSync.
5. Turn on the base stations and trackers. Look toward the stations from several places in the room and wait for LHSync to show Aligned.

ALVR and other streaming clients have yet to be verified. The v0.1.0 calibration wizard requires SteamVR to report the controller IDs PICO_CONTROLLER_LEFT and PICO_CONTROLLER_RIGHT.

## Tracker calibration

1. Rigidly attach one tracker to each controller and run Calibrate.exe.
2. Press Enter. Recording starts after four seconds and lasts 45 seconds. Move each hand slowly and independently from knee to shoulder height, forward, and to the sides. Rotate your wrists around different axes.
3. Once the profile is saved, restart SteamVR. Remove the trackers from the controllers and leave both powered on. Check alignment by touching the controller to a tracker at chest height and near your feet.

LHSync saves profiles in lhsync/bin/win64/pico-room-N.txt and selects them using the base stations and trackers. Recalibrate when moving to a different room or using different hardware. If the PC's IP address changes, rerun Headset/Install.cmd.
