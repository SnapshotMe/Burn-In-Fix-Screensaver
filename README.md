# Burn In Fix Screen Saver

Simple native Win32 screensaver written in C++ using GDI/BitBlt.

Includes 20 standard patterns and 8 turbo patterns for cycling pixels, stripes, checkerboards, noise, and polar gradients.

## Notes

This screensaver is mainly meant for fixing image retention on IPS and VA panels.

Do not use this on OLED monitors to prevent burn in. OLED panels already prevent burn in effectively when the display is turned off through Windows Power Settings, and running flashing patterns will only wear the panel unnecessarily.

Note for OLED users: setting Windows Power Settings to turn off the display is better than using the built in Blank screensaver.

Warning: contains rapidly flashing imagery.

## Usage

Right click `FixBurnIn.scr` and choose **Install** (or copy it to `C:\Windows\System32` and select it from Screen Saver Settings).

Settings are saved under `HKCU\Software\FixBurnInScr`.

In repair mode, mouse movement is ignored. Use `Space` or Left Click to pause/resume, and `ESC` or Right Click to exit.

## Building

### MSVC

```bat
cl /O2 /MT /std:c++17 /EHsc /DUNICODE /D_UNICODE FixBurnIn.cpp /link /SUBSYSTEM:WINDOWS /OUT:FixBurnIn.scr
```

### MinGW / GCC

```sh
g++ -O3 -std=c++17 -mwindows -municode -static -static-libgcc -static-libstdc++ FixBurnIn.cpp -o FixBurnIn.scr -lgdi32 -luser32 -ladvapi32 -lwinmm -lshell32 -lcomctl32
```