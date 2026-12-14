# ReichArch icon theme

Purple/black/green replacements for the desktop's common icon names:

`folder`, `user-home`, `utilities-terminal`, `system-file-manager`,
`preferences-system`, `view-refresh`, `application-exit`, `system-shutdown`,
`applications-system`, `system-search`.

Installed as `/usr/share/icons/ReichArch` (index.theme + scalable SVGs; 48 and
256 px PNG fallbacks). `render.sh` regenerates the PNGs.

Enable it for the session with `~/.config/gtk-{3,4}.0/settings.ini`:

```ini
[Settings]
gtk-icon-theme-name=ReichArch
gtk-application-prefer-dark-theme=1
gtk-theme-name=Adwaita-dark
```

The theme inherits `Adwaita,hicolor`, so only the names above are overridden.
