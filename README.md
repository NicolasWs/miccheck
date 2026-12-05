# Mic Check

![Mic Check showing a muted microphone](docs/screenshot.png)

Joined a Meet or Teams call and nobody can hear you? Mic Check shows what on
your computer is stopping the microphone, and fixes it in one click. It
watches PipeWire live, so the window updates the moment something changes.

It checks:

- **No microphone**, or the default input set to a speaker monitor
- **Muted**: the microphone, a source feeding a virtual microphone (echo
  cancellation, the Asahi DSP chain), or one application's recording stream
- **Volume** at or near zero, and an **unplugged** input port selected
- **Card profiles** with no input: a Bluetooth headset in music (A2DP) mode,
  or a sound card switched off
- **Taken by another program**: a process holding the ALSA capture device
  directly, or a PipeWire device in an error state
- **Browser blocks**: Chromium, Chrome, Brave, Edge, and Vivaldi profiles
  that block the microphone on a site, or on every site
- **Silence**: a live test that tells a working microphone from a hardware
  mute that sends pure digital silence

It also lists which applications are recording right now and from which
microphone.

## Shortcuts

| Key   | Action                                  |
|-------|-----------------------------------------|
| Space | Start or stop the sound test            |
| F     | Fix everything that can be fixed safely |
| R     | Check again                             |
| ?     | Show or hide shortcuts                  |
| Q     | Quit                                    |

"Fix all" only changes PipeWire settings. Stopping another program or
restarting the audio server always waits for you to click it.

## Commands

```sh
miccheck check          # diagnose once; exit 1 if something stops the microphone
miccheck check --json   # the same, for scripts and agents
miccheck watch          # notify when an app starts recording while the mic is broken
```

To be warned as soon as a call opens a broken microphone, start the watcher
with the desktop, for example in `~/.config/hypr/autostart.conf`:

```
exec-once = miccheck watch
```

## Build

```sh
bin/build     # build/miccheck
bin/test      # run the tests offscreen
bin/install   # build and install the package, so it shows in the launcher
```

Needs `qmake6`, `make`, a C++ compiler, and Qt 6 base, declarative,
multimedia, and Wayland, all part of Omarchy, plus `pactl`, `pw-dump`, and
`amixer` at run time.
