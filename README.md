# Tissue Pull

![Tissue Pull](tissue-pull.gif)

A minimize effect for KDE Plasma 6. Minimized windows get pinched like a tissue at the point nearest their taskbar icon and pulled through a small hole into it, using a real cloth simulation with folds, creases and shading. Restoring plays it backwards.

Settings: System Settings > Window Management > Desktop Effects > Tissue Pull.

Also on the KDE Store: https://store.kde.org/p/2383720

## Install

Install the build dependencies. On Fedora:

```
sudo dnf install cmake gcc-c++ extra-cmake-modules kwin-devel kf6-kconfig-devel kf6-kcoreaddons-devel kf6-kcmutils-devel qt6-qtbase-devel libepoxy-devel
```

On other distributions, install the development packages for KWin, KF6 KCMUtils, KConfig and KCoreAddons, Qt 6 and libepoxy, plus cmake and extra-cmake-modules.

Then run:

```
./install.sh
```

It builds the effect and installs it with sudo. Turn it on in Desktop Effects. Rebuild after every Plasma update, because the effect is compiled against the installed KWin.

## Uninstall

```
./uninstall.sh
```

## License

GPL-2.0-or-later
