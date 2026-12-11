# wl-paper

Live wallpapers for Wayland compositors supporting `wlr-layer-shell`. This project is inspired by mpvpaper and would probably never be created without it. The main goal is to fix the memory leaks caused due to mpvpaper.

# Usage

```
Usage: wl-paper [options] <filename>

Options:
  -n, --no-audio  play the video without sound
  -h, --help      show this help and exit
```
# Installation

Use an AUR Helper such as yay
```
yay -S wl-paper-git
```

## macOS

Install VLC as it provides the library then build:
```
brew install --cask vlc
make
./build/out/wl-paper-macos [wallpaper file]
or just select a wallpaper in the menu icon
```
If your VLC install is somewhere else, pass `make VLC_DIR={your vlc path}/Contents/MacOS`.

# Dependencies
This project uses the following libraries:

- wayland (Linux)
- libglvnd
- libvlc
- vlc-plugins-base
- vlc-plugin-ffmpeg

# Background

This was basically created as mpvpaper (the project I depended on for live wallpapers) showed major memory leaks. This project aims to provide much of the same functionality as mpv paper but with _hopefully_ lesser memory leaks.

This works by utilizing LibVLC instead of libMPV. MPV's render loop seems to have a flaw or memory leak (valgrind was proving difficult so Im not entirely sure) so we're using LibVLC (god awful documentation btw) with our own OpenGL Render pipeline to fix the issue :)
