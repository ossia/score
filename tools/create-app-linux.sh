#!/bin/bash
set -euo pipefail

# Linux AppImage repackaging script for custom ossia score applications

PLATFORM="$1"
shift
QML_ITEMS=("$@")

# Extract architecture
case "$PLATFORM" in
    linux-x86_64) export ARCH="x86_64" ;;
    linux-aarch64) export ARCH="aarch64" ;;
    *) echo "Error: Invalid Linux platform: $PLATFORM"; exit 1 ;;
esac

echo "Creating Linux AppImage for $ARCH..."

cd "$WORK_DIR"

# Use local installer or download from GitHub
if [[ -n "$LOCAL_INSTALLER" ]]; then
    echo "Using local AppImage: $LOCAL_INSTALLER"

    # Validate it's an AppImage
    if [[ ! "$LOCAL_INSTALLER" =~ \.AppImage$ ]]; then
        echo "Error: Local installer must be an .AppImage file for Linux"
        exit 1
    fi

    cp "$LOCAL_INSTALLER" "score-original.AppImage"
    chmod +x score-original.AppImage
else
    # Download the official AppImage
    # URL format differs between versioned releases and continuous builds
    if [[ "$RELEASE_TAG" == "continuous" ]]; then
        APPIMAGE_NAME="ossia.score-master-linux-${ARCH}.AppImage"
    else
        # Remove 'v' prefix if present for the version in the filename
        VERSION="${RELEASE_TAG#v}"
        APPIMAGE_NAME="ossia.score-${VERSION}-linux-${ARCH}.AppImage"
    fi
    APPIMAGE_URL="https://github.com/ossia/score/releases/download/${RELEASE_TAG}/${APPIMAGE_NAME}"

    echo "Downloading: $APPIMAGE_URL"

    if ! curl -L -f -o "score-original.AppImage" "$APPIMAGE_URL"; then
        echo "Error: Failed to download AppImage from $APPIMAGE_URL"
        exit 1
    fi

    chmod +x score-original.AppImage
fi

# Extract the AppImage
echo "Extracting AppImage..."
./score-original.AppImage --appimage-extract > /dev/null 2>&1

if [[ ! -d "squashfs-root" ]]; then
    echo "Error: Failed to extract AppImage"
    exit 1
fi

# Recent type2 runtimes extract directories as 0700, which current
# appimagetool rejects when repacking the AppDir: restore usual modes.
chmod -R u+rwX,go+rX squashfs-root

cd squashfs-root
mv usr/bin/ossia-score usr/bin/app-bin

# Copy QML files and directories
echo "Adding custom QML files..."
QML_DEST="usr/bin/qml"
mkdir -p "$QML_DEST"

for item in "${QML_ITEMS[@]}"; do
    if [[ -f "$item" ]]; then
        echo "  Copying file: $(basename "$item")"
        cp "$item" "$QML_DEST/"
    elif [[ -d "$item" ]]; then
        echo "  Copying directory contents: $(basename "$item")"
        # Copy contents of directory, not the directory itself
        cp -r "$item"/* "$QML_DEST/" 2>/dev/null || true
        # Also copy hidden files
        cp -r "$item"/.[!.]* "$QML_DEST/" 2>/dev/null || true
    fi
done

# Copy score file and directory content if provided
if [[ -n "$SCORE_FILE" ]]; then
    SCORE_DEST="usr/bin"
    SCORE_DIR="$(dirname "$SCORE_FILE")"
    mkdir -p "$SCORE_DEST"
    echo "Adding score file..."
    cp "$SCORE_FILE" "$SCORE_DEST/"
    echo "  Copying directory contents: $(basename "$SCORE_DIR")"
    cp -r "$SCORE_DIR"/* "$SCORE_DEST/" 2>/dev/null || true
fi

# Create rcc
if [[ -n "$APP_QRC" ]]; then
    rcc "$APP_QRC" -o "usr/bin/resources.rcc"
fi

# score looks for it in ../lib/gstreamer from its executable (GStreamerBundle.hpp).
# Out of usr/lib, which AppRun puts on LD_LIBRARY_PATH: the bundle's libraries
# find each other through their rpath and must not shadow the host's.
if [[ -n "$APP_GSTREAMER" ]]; then
    echo "Adding GStreamer..."
    mkdir -p usr/lib/gstreamer
    cp -a "$APP_GSTREAMER"/. usr/lib/gstreamer/
fi

# Create custom AppRun script
echo "Creating custom launcher..."

    cat > AppRun << APPRUN_EOF
#!/bin/bash

export SCORE_CUSTOM_APP_ORGANIZATION_NAME="$APP_ORGANIZATION"
export SCORE_CUSTOM_APP_ORGANIZATION_DOMAIN="$APP_DOMAIN"
export SCORE_CUSTOM_APP_APPLICATION_NAME="$APP_NAME"
export SCORE_CUSTOM_APP_APPLICATION_VERSION="$APP_VERSION"

# Resolve app package path
CONF_FILE="\$HOME/.config/\$SCORE_CUSTOM_APP_ORGANIZATION_NAME/\$SCORE_CUSTOM_APP_APPLICATION_NAME.conf"

if [[ -f "\$CONF_FILE" ]]; then
    # Extract RootPath from the [Library] section
    ROOT_PATH=\$(sed -n '/^\[Library\]/,/^\[/{s/^RootPath=//p}' "\$CONF_FILE")
fi

# Fall back to default if conf doesn't exist or RootPath wasn't found
if [[ -z "\$ROOT_PATH" ]]; then
    ROOT_PATH="\$HOME/Documents/\$SCORE_CUSTOM_APP_ORGANIZATION_NAME/\$SCORE_CUSTOM_APP_APPLICATION_NAME"
fi

# Expand ~ if present (in case the conf file contains a literal ~)
ROOT_PATH="\${ROOT_PATH/#\~/\$HOME}"

# Build LD_LIBRARY_PATH from subfolders containing shared libs. Not those of
# hidden folders (.incoming-*: an install in progress or interrupted), nor of a
# package folder which score could not remove and will at its next start.
SUPPORT_DIR="\$ROOT_PATH/support"

if [[ -d "\$SUPPORT_DIR" ]]; then
    while IFS= read -r -d '' dir; do
        package="\${dir#"\$SUPPORT_DIR"/}"
        package="\${package%%/*}"
        [[ -e "\$SUPPORT_DIR/\$package/.score-remove" ]] && continue
        # Check if this directory directly contains any .so files
        if compgen -G "\$dir"/*.so > /dev/null 2>&1 || \
           compgen -G "\$dir"/*.so.* > /dev/null 2>&1; then
            if [[ -z "\${LD_LIBRARY_PATH-}" ]]; then
                LD_LIBRARY_PATH="\$dir"
            else
                LD_LIBRARY_PATH="\$dir:\$LD_LIBRARY_PATH"
            fi
        fi
    done < <(find "\$SUPPORT_DIR" -mindepth 1 -name '.*' -prune -o -type d -print0)
fi

export QML2_IMPORT_PATH="\${APPDIR}/usr/bin/qml/"
export LD_LIBRARY_PATH="\${APPIMAGE_LIBRARY_PATH}:\${APPDIR}/usr/lib:\${LD_LIBRARY_PATH}"
"\${APPDIR}/usr/bin/linuxcheck" "\${APPDIR}/usr/bin/app-bin"
APPRUN_EOF

if [[ -n "$APP_ENVIRONMENT" ]]; then
    cat "$APP_ENVIRONMENT" >> AppRun
fi

cat >> AppRun << 'APPRUN_EOF'

# --debug opens the score editor window alongside the custom UI
UI_FLAG="--ui"
SCORE_ARGS=()
for arg in "$@"; do
    if [[ "$arg" == "--debug" ]]; then
        UI_FLAG="--ui-debug"
    else
        SCORE_ARGS+=("$arg")
    fi
done
APPRUN_EOF

if [[ -n "$SCORE_BASENAME" ]]; then
    # With score
    cat >> AppRun << APPRUN_EOF

# Launch with custom UI and score
exec "\${APPDIR}/usr/bin/app-bin" \
    ${AUTOPLAY} \
    "\${UI_FLAG}" "\${APPDIR}/usr/bin/qml/${MAIN_QML}" \
    "\${APPDIR}/usr/bin/${SCORE_BASENAME}" \
    "\${SCORE_ARGS[@]}"
APPRUN_EOF
else
    # Without custom score
    cat >> AppRun << APPRUN_EOF

# Launch with custom UI
exec "\${APPDIR}/usr/bin/app-bin" \
    ${AUTOPLAY} \
    "\${UI_FLAG}" "\${APPDIR}/usr/bin/qml/${MAIN_QML}" \
    "\${SCORE_ARGS[@]}"
APPRUN_EOF
fi

chmod +x AppRun

# Drop the base app's identity. The AppDir we just unpacked is ossia score's, so
# it carries score's own .desktop file, its icon and its freedesktop entries under
# usr/share. Desktop environments that integrate an AppImage read those: leaving
# them beside the branded ones puts "ossia score", with score's icon, in the
# launcher next to -- or instead of -- the app. We're in squashfs-root here.
shopt -s nullglob
for desktop in *.desktop; do
  [[ "$desktop" == "${APP_NAME_SAFE}.desktop" ]] && continue
  base="${desktop%.desktop}"
  echo "  dropping base app entry: $desktop"
  rm -f "$desktop" "$base".png "$base".svg "$base".xpm
  rm -f "usr/share/applications/$desktop"
  rm -f "usr/share/metainfo/$base".appdata.xml "usr/share/metainfo/$base".metainfo.xml
  rm -f "usr/share/pixmaps/$base".png "usr/share/pixmaps/$base".svg
  rm -f usr/share/icons/*/*/apps/"$base".png usr/share/icons/*/*/apps/"$base".svg
done
shopt -u nullglob

# Write the desktop file
# Custom apps ship their own score, so they deliberately declare no MimeType:
# the .score association stays with ossia score itself.
cat > "${APP_NAME_SAFE}.desktop" << DESKTOP_EOF
[Desktop Entry]
Version=1.5
Type=Application
Name=${APP_NAME}
Comment=${APP_DESCRIPTION}
Exec=app-bin
Terminal=false
StartupNotify=true
StartupWMClass=app-bin
Categories=AudioVideo;
X-AppImage-Name=${APP_NAME}
X-AppImage-Version=${APP_VERSION:-1.0.0}
X-AppImage-Arch=${ARCH}
Icon=${APP_NAME_SAFE}
DESKTOP_EOF

# Update icons. create-app.sh has already checked the file is there, unless the
# caller set SCORE_ALLOW_DEFAULT_ICON=1 -- then the AppImage gets no icon at all,
# which is at least honest about not having one.
if [[ -f "${APP_ICON_PNG}" ]]; then
  cp "${APP_ICON_PNG}" "${APP_NAME_SAFE}.png"
  cp "${APP_ICON_PNG}" ".DirIcon"
else
  echo "Warning: no --app-png, the AppImage ships without an icon"
fi

# Download appimagetool if needed
cd "$WORK_DIR"
if [[ ! -f "appimagetool-${ARCH}.AppImage" ]]; then
    echo "Downloading appimagetool..."
    curl -L -f -o "appimagetool-${ARCH}.AppImage" \
        "https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-${ARCH}.AppImage"
    chmod +x "appimagetool-${ARCH}.AppImage"
fi

# Download runtime if needed
if [[ ! -f "runtime-${ARCH}" ]]; then
    echo "Downloading AppImage runtime..."
    curl -L -f -o "runtime-${ARCH}" \
        "https://github.com/AppImage/type2-runtime/releases/download/continuous/runtime-${ARCH}"
    chmod +x "runtime-${ARCH}"
fi

# Repackage the AppImage
echo "Repackaging AppImage..."
OUTPUT_APPIMAGE="${APP_NAME_SAFE}-${PLATFORM}.AppImage"

./appimagetool-${ARCH}.AppImage -n squashfs-root "$OUTPUT_APPIMAGE" \
    --runtime-file "runtime-${ARCH}"

if [[ ! -f "$OUTPUT_APPIMAGE" ]]; then
    echo "Error: Failed to create AppImage"
    exit 1
fi

chmod +x "$OUTPUT_APPIMAGE"

# Move to output directory
mv "$OUTPUT_APPIMAGE" "$OUTPUT_DIR/"

echo "✓ Created: $OUTPUT_DIR/$OUTPUT_APPIMAGE"

# Create a simple run script
cat > "$OUTPUT_DIR/${APP_NAME_SAFE}-${PLATFORM}.sh" << EOF
#!/bin/bash
# Launcher script for ${APP_NAME}
SCRIPT_DIR="\$(cd "\$(dirname "\${BASH_SOURCE[0]}")" && pwd)"
exec "\$SCRIPT_DIR/$OUTPUT_APPIMAGE" "\$@"
EOF

chmod +x "$OUTPUT_DIR/${APP_NAME_SAFE}-${PLATFORM}.sh"

echo "✓ Linux package created successfully"
