#!/bin/sh
set -e
cd "$(dirname "$0")"

cmake -B build -DCMAKE_INSTALL_PREFIX=/usr -DKDE_INSTALL_USE_QT_SYS_PATHS=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
rm -rf build/stage
DESTDIR="$PWD/build/stage" cmake --install build

# Replace files instead of overwriting them: KWin may have the old plugin loaded.
(cd build/stage && find . -type f) | while read -r f; do
    sudo rm -f "/$f"
    sudo install -Dm755 "build/stage/$f" "/$f"
done

if dbus-send --session --print-reply --dest=org.kde.KWin /Effects org.kde.kwin.Effects.isEffectLoaded string:tissuepull 2>/dev/null | grep -q "boolean true"; then
    echo "Tissue Pull updated. Log out and back in to run the new version."
else
    echo "Tissue Pull installed. Turn it on in System Settings > Window Management > Desktop Effects."
fi
