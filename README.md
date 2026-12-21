# yadwde: the yadwOS desktop

> **Moved:** yadwde now lives in [yadw-userland](https://github.com/walizka/yadw-userland), rewritten as its own
> compositor with animations, real icons and an About app. This repo keeps the first version.

The desktop of [yadwOS PC](https://github.com/walizka/yadwos-pc), written from scratch: one small C program
on X11 (about 900 lines, Xlib + Xft) that is the whole desktop, macOS-style.

- **windows** get a title bar with close / minimize / zoom buttons; drag the title to move, the edge to resize,
  double-click the title to zoom
- **top bar**: the **Y** menu (About yadwOS, Terminal, Apps, Log Out, Restart, Shut Down), the active app's name,
  battery and clock
- **dock**: app icons; click to open, a dot shows running apps, click again to bring the window back or hide it
- **launcher**: type a program name and press Enter; if it isn't installed, Enter installs it with `pkg`
- **wallpaper** in yadwOS colors

## Keys

Super or Alt (Super alone often goes to the host when yadwOS runs in QEMU):

| keys | what |
|---|---|
| Super/Alt + Enter | terminal |
| Super/Alt + Space | launcher |
| Alt + Tab | next window |
| Alt + F4, Super + Q | close the window |
| Super + F | zoom |
| Super + M | minimize |

## Dock apps

Edit `~/.config/yadwde/dock` (see `dock.example`): `Name | command | window class | #color | icon text`.

## Build

```sh
make            # needs libX11 and libXft
make install    # to /usr/local/bin
```

Then start it from `~/.xinitrc` with `exec yadwde`.
