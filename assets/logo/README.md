# ReichArch logo

Retro purple / black / green mark: a terminal window with a green `>_` prompt.
The circular orb is a simplified version for the 24 px panel button.

| File | Use |
| --- | --- |
| `reicharch.svg` | master app icon (rounded square, terminal mark) |
| `reicharch-orb.svg` | circular Start orb / avatar (simplified terminal) |
| `concepts/` | alternative directions considered (monogram, terminal, hex, arch) |
| `png/reicharch-*.png` | rendered sizes for the OS and app |
| `render.sh` | reproduce the PNGs with `rsvg-convert` |

## Palette

- black `#050307`, deep purple `#140827`
- neon purple `#9d4edd`, highlight `#e2c4ff`
- phosphor green `#3ddc84`, highlight `#b6ffd6`

## Render

```sh
./render.sh
```

## Installed paths (rootfs)

```text
/usr/share/icons/hicolor/scalable/apps/reicharch.svg
/usr/share/icons/hicolor/scalable/apps/reicharch-orb.svg
/usr/share/icons/hicolor/256x256/apps/reicharch.png
/usr/share/icons/hicolor/128x128/apps/reicharch-orb.png
/usr/share/pixmaps/reicharch.png
/usr/share/pixmaps/reicharch-orb.png
```

The panel loads `reicharch-orb.png`; the Android launcher icon mirrors the
vector in `res/drawable/ic_launcher.xml`; `Bootstrap` installs the PNGs on a
fresh rootfs.

The logo is part of the project and uses the same license as reichdesk.
