<p align="center">
  <img src="docs/icon.png" width="128" alt="reMic logo">
</p>

<h1 align="center">reMic</h1>

<p align="center">
  <b>Turn any Mac app's audio into a microphone.</b><br>
  Built so OpenAI's Skydive can hear FL Studio, not just you.
</p>

<p align="center">
  <img src="docs/screenshot.png" width="440" alt="reMic switched on, sharing FL Studio's audio along with a microphone">
</p>

## Why

Skydive in the ChatGPT Mac app can control your computer by voice, but it only listens to a microphone. Ask it to help with a beat in FL Studio and it can't hear the beat.

reMic adds a microphone called **reMic** to your Mac. It carries the sound of the apps you pick, mixed with your own voice. Choose it in ChatGPT, or in any other app that takes a microphone.

- **Pick your apps.** FL Studio is selected for you if it's running.
- **Keep talking.** Your real mic is mixed in, with its own volume.
- **Keep listening.** Apps still play through your speakers or headphones as usual.
- **Stays on your Mac.** reMic doesn't record, save or upload audio. The app you use the reMic microphone in has its own privacy policy.

## Install

There's no ready-made download yet, so you build it yourself. You need macOS 14.4 or later and Apple's Command Line Tools (`xcode-select --install`). It has been tested on one Apple silicon Mac running macOS 27.

Download this repository, open Terminal in its folder, and run:

```sh
./build.sh
open build/reMic.app
```

Then click **Add Microphone** and enter your password. Mac audio restarts for a moment, so save your work and stop any recording first.

<p align="center">
  <img src="docs/setup.png" width="440" alt="reMic's one-time setup screen with an Add Microphone button">
</p>

## Use

1. Pick the apps you want to share and switch reMic on.
2. Allow microphone and audio capture access when macOS asks.
3. In ChatGPT, choose **reMic** as the microphone. If there's no such option, turn on **Use as the Mac's microphone** in reMic.

Wear headphones, or your mic will pick up the music from your speakers too. Closing the window keeps reMic running; quitting stops it.

## Troubleshooting

| Problem | Try |
| --- | --- |
| App audio meter stays flat while music plays | Click **Allow audio capture…** under the meter and allow reMic |
| ChatGPT doesn't list reMic | Quit and reopen ChatGPT |
| ChatGPT hears nothing | Check that reMic is open and switched on |
| Permissions are asked for again | Expected after rebuilding the app |

## Uninstall

Choose **reMic > Remove reMic Microphone…** in the menu bar, then delete the app.

## How it works

```
chosen apps ──(Core Audio tap)──┐
                                ├─► mixer ─► hidden "reMic Feed" output ─► "reMic" microphone
your mic ───────────────────────┘
```

- `driver/`: the virtual microphone, an AudioServerPlugIn written in C
- `app/Mixer.c`: resampling, clock-drift correction, mixing and limiting
- `app/*.swift`: audio capture and the SwiftUI interface
- `test.sh`: offline checks for the driver and mixer; run it after `build.sh`

## License

[MIT](LICENSE). Use it, change it, share it.

Enjoying reMic? If you'd like:

[![Cheers with a Masala Chhaachh](https://img.shields.io/badge/Cheers_with_a-Masala_Chhaachh_🥛-5CE1C2?style=for-the-badge&labelColor=1C1F2A)](https://paypal.me/toJayB)

---

reMic is an independent project. It isn't affiliated with or endorsed by OpenAI or Image-Line. ChatGPT and FL Studio are trademarks of their owners.
