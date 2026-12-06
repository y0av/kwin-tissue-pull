#!/bin/sh
kwriteconfig6 --file kwinrc --group Plugins --key tissuepullEnabled --delete
dbus-send --session --print-reply --dest=org.kde.KWin /Effects org.kde.kwin.Effects.unloadEffect string:tissuepull >/dev/null 2>&1

plugins="$(qtpaths6 --query QT_INSTALL_PLUGINS)"
sudo rm -f "$plugins/kwin/effects/plugins/tissuepull.so" "$plugins/kwin/effects/configs/kwin_tissuepull_config.so"
echo "Tissue Pull removed. Pick another minimize animation in System Settings > Window Management > Desktop Effects."
