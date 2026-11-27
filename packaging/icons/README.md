# ycode's icon

Taken from yttt (`../yttt/assets/app-icon`, the same author's terminal app) on 2026-11-28: an angular Y with a
terminal prompt and underscore cursor on a dark rounded tile. `source/ycode-icon.svg` is the source; the rest
was generated from it there (`scripts/build-app-icons.sh` in yttt) and copied as is:

- `macos/AppIcon.icns`: the app bundle's icon (`CFBundleIconFile`, CMakeLists.txt with YCODE_MACOS_BUNDLE).
- `windows/AppIcon.ico`: the executable's icon (`packaging/windows/ycode.rc`).
- `png/*.png`: 16 to 1024 pixels, for Linux desktop files and documents.
- `tray/*.rgba`: 36 x 36 RGBA, foreground only: `template.rgba` for the macOS menu bar (black template), `color.rgba`
  for the Windows tray. Not used yet (research/ycode-core拆分设计.html 18: a menu bar indicator is for later).

The in-app logo (`ui/look/icons.c` `ui_icon_logo`) draws the SVG's three shapes as polygons, so it is sharp at any size
and needs no image decoding; keep it in step when the SVG changes.
