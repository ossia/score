#!/usr/bin/env bash
# Assembles a GStreamer runtime for an application package to ship, as one
# prefix (bin/, lib/, libexec/) that create-app.sh --gstreamer copies into the
# package. score uses it instead of any GStreamer installed on the computer:
# see src/plugins/score-plugin-gfx/Gfx/GStreamer/GStreamerBundle.hpp.
#
#   fetch-gstreamer.sh --platform <platform> --output <dir>
#                      [--linux-tarball <file or https URL>]
#                      [--linux-tarball-sha256 <checksum>]
#
# macOS and Windows: the official binaries, as published on PyPI by the
# GStreamer project (the same cerbero build as the installers, in zip files
# rather than installers), with the GPL and patent-encumbered plug-ins. Only
# Python and GTK are left out.
# Linux: GStreamer does not publish binaries for it. By default, a runtime
# tarball made with cerbero ("package --tarball gstreamer-1.0") on AlmaLinux 9,
# the base of score's AppImage, published with the ossia SDK; --linux-tarball
# gives another one, with its checksum if it is a URL.
set -euo pipefail

GST_VERSION=1.28.9

# url sha256, for each wheel. Left out: gstreamer_python, gstreamer_gtk,
# gstreamer_plugins_frei0r, gstreamer_debuginfo.
WHEELS_WINDOWS_X86_64=(
    "https://files.pythonhosted.org/packages/02/59/e1e66a76286e538cb250a7a0bd57656933f5844d8ee77519b67102dcabcf/gstreamer_libs-1.28.9-cp39-abi3-win_amd64.whl 624c342cea158a877832fc238adc3223327aaf0f36582f4e3007229de4308157"
    "https://files.pythonhosted.org/packages/12/c5/06069d55e4a1c7382db21976485e818e741d8003579f7b806f6eb193796b/gstreamer_plugins-1.28.9-cp39-abi3-win_amd64.whl b2f66ed28b6b45f5390cbe026474dfd7bf152c81218d038e59cff34e95ec5897"
    "https://files.pythonhosted.org/packages/51/ce/6e7b0fac572ac563bc99bbd0345c69f470ea6c43ff9ff0bc512e977e048e/gstreamer_plugins_libs-1.28.9-cp39-abi3-win_amd64.whl 28d92c207de093461d1711ea2c5f2ca1f66bd62b79017e335f7d751fa1965629"
    "https://files.pythonhosted.org/packages/d4/77/43d4a951d6062222f2b96d7cd1a822baf8837bdf0ef0d60abbe6d4fa54a5/gstreamer_plugins_gpl-1.28.9-cp39-abi3-win_amd64.whl 890e78145211c64e485e9064ce1ce39e71a44fdcd24b4d1a06c2aab94bdec831"
    "https://files.pythonhosted.org/packages/8d/7c/d5115128c8c89ab2021f96ce5af672007e41f323d012e45e5f2750bb60ed/gstreamer_plugins_gpl_restricted-1.28.9-cp39-abi3-win_amd64.whl e29e9849ab06ed1b648af2ad7caff436b72fc64d6c3780baaaf487468514561b"
    "https://files.pythonhosted.org/packages/28/d9/8088074ef54d0cae8581fb1bf982ec47b5d838e2157164ea2733b76ece22/gstreamer_plugins_restricted-1.28.9-cp39-abi3-win_amd64.whl 3d9a213fa62360b7a349d5810c3d4d7d032bd82a78ad1eb82c9c46f7b583902c"
    "https://files.pythonhosted.org/packages/8c/4f/a8417a538cce5e9769867e6c585bd690458d7b34fa7c4491daf73650766a/gstreamer_cli-1.28.9-cp39-abi3-win_amd64.whl 117e294fce898fbd8e853557938bf2c06e33a822f9935cac5dc113699b0dd2df"
    "https://files.pythonhosted.org/packages/25/e9/1b3d79c7205788cd064c99762f4649ffb57c413c5eb0d48163c1b765ce7a/gstreamer_ext_runtime-1.28.9-cp39-abi3-win_amd64.whl dd9994cd35777c02a740a09063094021772ac0d2386998d722e65c09e8e0aafd"
)
WHEELS_MACOS_UNIVERSAL=(
    "https://files.pythonhosted.org/packages/0a/3d/c77ad59f2fc7703d470ca201d87dfa28544fcb0cb8e878bc485e6689ccc3/gstreamer_libs-1.28.9-cp39-abi3-macosx_10_13_universal2.whl 95e7028e8e8a9f2974ac2fb41f3ff04d7608d2333915192b325ac2264aaa08f8"
    "https://files.pythonhosted.org/packages/8b/4d/4f2eaf7a516c10bce56d6eeb60e6ac28e06630eda73a50d403df6986ed42/gstreamer_plugins-1.28.9-cp39-abi3-macosx_10_13_universal2.whl 6efbb36d19ed14fd15bff983c30d631013b7a373f28a9792290f72e016ce890f"
    "https://files.pythonhosted.org/packages/f5/d4/f012a4d992954e3771eb7557d95e3d6b3c23cc05d926d60bd782f399a0c3/gstreamer_plugins_libs-1.28.9-cp39-abi3-macosx_10_13_universal2.whl 13c9a67983cd32fa183c82395241fc6c002b51cdf38760be9bcac4e9ad187dc0"
    "https://files.pythonhosted.org/packages/a9/76/57908f762a54011449b8ece7bf34ddd84a8ad9d50714a3a252d2e2ffb6b5/gstreamer_plugins_gpl-1.28.9-cp39-abi3-macosx_10_13_universal2.whl c6fb94f57351a4a8ba58a5822c2895655dcb656e5e1649a477e8582dd9d4147c"
    "https://files.pythonhosted.org/packages/13/a1/841de4196edf937a5e5a4dcb382e6f0d857acf0c5a2c797720cc36faa1be/gstreamer_plugins_gpl_restricted-1.28.9-cp39-abi3-macosx_10_13_universal2.whl 863393bd0ac70c621b8f0167a07b3fd87c7eba5dd53eed0e5d174f5fc5e04124"
    "https://files.pythonhosted.org/packages/ff/b1/969b8087b7bca3264bf7e3e3324b721764ccf8ce0b0fdaafe99eb071af16/gstreamer_plugins_restricted-1.28.9-cp39-abi3-macosx_10_13_universal2.whl 4de3ebd1ff51fc2d76a721dc1d079ffcc437b96c1d7a481e44b98014168af059"
    "https://files.pythonhosted.org/packages/0e/cf/9ed0155192985cd5c038c8b704c222048b0b56ac6968368751ca725da55f/gstreamer_cli-1.28.9-cp39-abi3-macosx_10_13_universal2.whl 4c8bcfe6cd48375135644f6ad52a0ad43a35f5ab0bb649dbd7288176522164f8"
    "https://files.pythonhosted.org/packages/59/4f/fba6a86730eff326e8f5c84d99a56b2b5640632069898840dc3064697ba7/gstreamer_ext_runtime-1.28.9-cp39-abi3-macosx_10_13_universal2.whl 9729715c7295434f01d47da9af423b2177957767e34275ef3b41f81666bd24c3"
)

LINUX_X86_64_TARBALL="https://github.com/ossia/sdk/releases/download/sdk46/gstreamer-1.0-linux-x86_64-1.28.9.tar.xz 20aa3af8d61bb5a762a41b21be6ab7709048cac74a1ef32654336c4e83ee0c8f"

usage() {
    sed -n '2,18p' "$0" | sed 's/^# \{0,1\}//'
    exit 1
}

PLATFORM=""
OUTPUT=""
LINUX_TARBALL=""
LINUX_TARBALL_SHA256=""
while [[ $# -gt 0 ]]; do
    case "$1" in
        --platform) PLATFORM="$2"; shift 2 ;;
        --output) OUTPUT="$2"; shift 2 ;;
        --linux-tarball) LINUX_TARBALL="$2"; shift 2 ;;
        --linux-tarball-sha256) LINUX_TARBALL_SHA256="$2"; shift 2 ;;
        -h|--help) usage ;;
        *) echo "Unknown option: $1" >&2; usage ;;
    esac
done
[[ -n "$PLATFORM" && -n "$OUTPUT" ]] || usage
if [[ -e "$OUTPUT" ]] && [[ -n "$(ls -A "$OUTPUT")" ]]; then
    echo "Error: $OUTPUT is not empty" >&2
    exit 1
fi
mkdir -p "$OUTPUT"
OUTPUT="$(cd "$OUTPUT" && pwd)"

CACHE="${SCORE_GSTREAMER_CACHE:-${XDG_CACHE_HOME:-$HOME/.cache}/score-gstreamer}"
mkdir -p "$CACHE"

sha256() {
    if command -v sha256sum > /dev/null; then sha256sum "$1" | cut -d' ' -f1
    else shasum -a 256 "$1" | cut -d' ' -f1
    fi
}

# fetch <url> <sha256>: prints the path of the verified download
fetch() {
    local url="$1" sum="$2"
    local file="$CACHE/$(basename "$url")"
    if [[ ! -f "$file" ]] || [[ "$(sha256 "$file")" != "$sum" ]]; then
        echo "Downloading $(basename "$url")" >&2
        curl -fL --proto "=https" --retry 3 -sS -o "$file.part" "$url"
        mv "$file.part" "$file"
    fi
    if [[ "$(sha256 "$file")" != "$sum" ]]; then
        echo "Error: checksum mismatch for $url" >&2
        exit 1
    fi
    echo "$file"
}

# extract_zip <zip> <dir>: Git Bash on Windows has no unzip, but 7-Zip or Python
extract_zip() {
    if command -v unzip > /dev/null; then unzip -q "$1" -d "$2"
    elif command -v 7z > /dev/null; then 7z x -y -bso0 -bsp0 "-o$2" "$1"
    elif command -v python3 > /dev/null; then python3 -m zipfile -e "$1" "$2"
    else echo "Error: unzip, 7z or python3 is needed to extract $1" >&2; exit 1
    fi
}

# Each wheel holds one part of the same prefix, under <name>.data/purelib/<name>/
merge_wheels() {
    local tmp
    tmp="$(mktemp -d)"
    for entry in "$@"; do
        local url="${entry% *}" sum="${entry#* }"
        local wheel name
        wheel="$(fetch "$url" "$sum")"
        name="$(basename "$wheel" | cut -d- -f1)"
        rm -rf "$tmp/$name"
        mkdir -p "$tmp/$name"
        extract_zip "$wheel" "$tmp/$name"
        local root
        root="$(echo "$tmp/$name"/*.data/purelib/"$name")"
        # Some libraries are in two of the wheels, identical
        cp -R "$root"/. "$OUTPUT"/
    done
    rm -rf "$tmp"
    # Their Python glue, and the gst-validate test launcher, written in Python
    find "$OUTPUT" -maxdepth 1 -name '*.py' -delete
    find "$OUTPUT" -name '__pycache__' -type d -prune -exec rm -rf {} +
    rm -rf "$OUTPUT/lib/gst-validate-launcher"
}

case "$PLATFORM" in
    windows)
        merge_wheels "${WHEELS_WINDOWS_X86_64[@]}"
        ;;
    macos-arm|macos-intel)
        merge_wheels "${WHEELS_MACOS_UNIVERSAL[@]}"
        # Wheels hold no symbolic links: libfoo.dylib, the name to link
        # against, is a copy of libfoo.N.dylib, the one loaded, unless the
        # library's own install name is the unversioned one.
        OTOOL="$(command -v otool || command -v llvm-otool || true)"
        if [[ -n "$OTOOL" ]]; then
            for lib in "$OUTPUT"/lib/lib*.dylib; do
                base="${lib%.dylib}"
                for versioned in "$base".[0-9]*.dylib; do
                    [[ -f "$versioned" && "$versioned" != "$lib" ]] || continue
                    cmp -s "$lib" "$versioned" || continue
                    id="$("$OTOOL" -D "$versioned" | tail -n 1)"
                    if [[ "$(basename "$id")" == "$(basename "$versioned")" ]]; then
                        rm -f "$lib"
                    fi
                    break
                done
            done
        fi
        # Only the architecture of the package
        arch=arm64
        [[ "$PLATFORM" == macos-intel ]] && arch=x86_64
        LIPO="$(command -v lipo || command -v llvm-lipo || true)"
        if [[ -n "$LIPO" ]]; then
            find "$OUTPUT" -type f | while read -r f; do
                if "$LIPO" -info "$f" 2> /dev/null | grep -q "^Architectures in the fat file"; then
                    "$LIPO" -thin "$arch" "$f" -output "$f.thin" && mv "$f.thin" "$f"
                fi
            done
        else
            echo "Warning: no lipo, the binaries keep both architectures" >&2
        fi
        ;;
    linux-x86_64|linux-aarch64)
        if [[ -n "$LINUX_TARBALL" ]]; then
            tarball="$LINUX_TARBALL"
            sum="$(echo "$LINUX_TARBALL_SHA256" | tr 'A-F' 'a-f')"
            if [[ "$tarball" == *://* ]]; then
                if [[ "$tarball" != https://* ]]; then
                    echo "Error: --linux-tarball only downloads from https:// URLs" >&2
                    exit 1
                fi
                if [[ ! "$sum" =~ ^[0-9a-f]{64}$ ]]; then
                    echo "Error: --linux-tarball needs --linux-tarball-sha256 for a URL" >&2
                    exit 1
                fi
                tarball="$(fetch "$tarball" "$sum")"
            elif [[ -n "$sum" && "$(sha256 "$tarball")" != "$sum" ]]; then
                echo "Error: checksum mismatch for $tarball" >&2
                exit 1
            fi
        elif [[ "$PLATFORM" == linux-x86_64 ]]; then
            tarball="$(fetch "${LINUX_X86_64_TARBALL% *}" "${LINUX_X86_64_TARBALL#* }")"
        else
            echo "Error: --linux-tarball is required for $PLATFORM (see the top of $0)" >&2
            exit 1
        fi
        tar -xf "$tarball" -C "$OUTPUT"
        # cerbero uses lib64 on Red Hat systems; score looks in lib
        if [[ -d "$OUTPUT/lib64" && ! -e "$OUTPUT/lib" ]]; then
            mv "$OUTPUT/lib64" "$OUTPUT/lib"
        fi
        # cerbero's Linux binaries have no rpath: they expect LD_LIBRARY_PATH.
        # Give each its way to lib/, so that they find each other wherever
        # the prefix is, and are found before the host's libraries.
        if ! command -v patchelf > /dev/null; then
            echo "Error: patchelf is required for $PLATFORM" >&2
            exit 1
        fi
        find "$OUTPUT" -type f | while read -r f; do
            [[ "$(head -c 4 "$f" | od -An -c | tr -d ' ')" == '177ELF' ]] || continue
            rel="${f#"$OUTPUT"/}"
            up=""
            while [[ "$rel" == */* ]]; do
                up="$up../"
                rel="${rel#*/}"
            done
            patchelf --set-rpath "\$ORIGIN/${up}lib" "$f"
        done
        ;;
    *)
        echo "Error: no GStreamer for platform $PLATFORM" >&2
        exit 1
        ;;
esac

# What only building against GStreamer needs
rm -rf "$OUTPUT/include" "$OUTPUT/lib/pkgconfig" "$OUTPUT/share/aclocal" \
       "$OUTPUT/share/gtk-doc" "$OUTPUT/share/doc" "$OUTPUT/share/man"
find "$OUTPUT/lib" \( -name '*.a' -o -name '*.la' -o -name '*.lib' \) -type f -delete
# Python is left out: its plug-in loader would only fail to load
rm -f "$OUTPUT"/lib/gstreamer-1.0/*gstpython.*

test -d "$OUTPUT/lib/gstreamer-1.0" || { echo "Error: no plug-ins in $OUTPUT" >&2; exit 1; }
echo "GStreamer $GST_VERSION for $PLATFORM in $OUTPUT ($(du -sh "$OUTPUT" | cut -f1))"
