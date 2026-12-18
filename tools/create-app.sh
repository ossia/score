#!/bin/bash
set -euo pipefail

# Main orchestrator script for creating custom ossia score applications
# This script fetches official releases and repackages them with custom QML and score files

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SCORE_SOURCE_DIR="$(realpath "$SCRIPT_DIR/..")"

# Default values
RELEASE_TAG="continuous"
QML_FILES=()
QML_DIRS=()
SCORE_FILE=""
OUTPUT_DIR=""
APP_NAME=""
APP_NAME_SAFE=""
APP_APPDATA_XML=""
APP_COPYRIGHT=""
APP_DESCRIPTION=""
APP_ENVIRONMENT=""
APP_INFO_PLIST=""
APP_GSTREAMER=""
APP_ORGANIZATION=""
APP_DOMAIN=""
APP_IDENTIFIER=""
APP_ICON_ICO=""
APP_ICON_ICNS=""
APP_ICON_PNG=""
APP_VERSION=""
APP_QRC=""
AUTOPLAY=""
PLATFORMS=()
LOCAL_INSTALLER=""

# Parse arguments
show_help() {
    cat << EOF
Usage: $0 [OPTIONS]

Create custom ossia score applications from official releases.

Required options:
    --qml FILE/DIR      QML file or directory to include (can be specified multiple times)
                        The first .qml file will be used as the main UI
    --output DIR        Output directory for generated packages
    --name NAME         Name of the custom application
    --app-name NAME     Name of the custom application

Optional:
    --score FILE        Score file to use
    --autoplay          Auto-play upon load
    --local-installer PATH
                        Use a local installer instead of downloading from GitHub.
                        Path to: .AppImage (Linux), .app or .dmg (macOS), or .exe (Windows)
                        When specified, --release is ignored.
    --release TAG       Release tag to use (default: continuous)
                        Ignored if --local-installer is specified.
    --platform PLAT     Platform to build for: linux-x86_64, linux-aarch64,
                        macos-intel, macos-arm, windows, windows-arm64, wasm
                        Can be specified multiple times. If not specified,
                        builds for current platform. 'wasm' produces a static
                        web bundle (served in a browser).
    --app-appdata-xml   Set the app appdata.xml file (Linux)
    --app-copyright     Set the app copyright (e.g. ossia.io)
    --app-description   Set the app description (one line max)
    --app-domain        Set the app domain (e.g. ossia.io)
    --app-environment   Set a file containing environment variables to set:
                        [export] KEY=VALUE lines, # comments. On macOS,
                        \$RESOURCES_DIR (Contents/Resources) is the only
                        variable expanded.
    --app-icns          Set the app icon (icns format, macOS). Required when
                        building for macOS, unless SCORE_ALLOW_DEFAULT_ICON=1.
    --app-ico           Set the app icon (ico format, Windows). Required when
                        building for Windows, unless SCORE_ALLOW_DEFAULT_ICON=1.
    --app-info-plist    Info.plist entries for the app, merged over score's
                        (macOS): e.g. NSCameraUsageDescription worded for the app
    --gstreamer         A GStreamer runtime to ship in the package, made for its
                        platform by tools/fetch-gstreamer.sh. score then uses it
                        instead of a GStreamer installed on the computer.
    --app-identifier    Set the app identifier (e.g. io.ossia.score); also the Windows AppUserModelID
    --app-organization  Set the app organization (e.g. ossia)
    --app-png           Set the app icon (png format, Linux). Required when
                        building for Linux, unless SCORE_ALLOW_DEFAULT_ICON=1.
    --app-qrc           Optional qrc resource file
    --app-version       Set the app version (e.g. 1.0-rc3)
    --help              Show this help message

Example:
    $0 --qml App.qml --qml ./extra-qml --score App.score \\
       --output ./MyApp --name "My Custom App"

    Or without a score file:
    $0 --qml App.qml --output ./MyApp --name "My Custom App"

    Using a local installer:
    $0 --qml App.qml --score App.score --local-installer ./ossia.score.AppImage \\
       --output ./MyApp --name "My Custom App"

This will create platform-specific packages that launch score with:
    --ui App.qml [App.score] [--autoplay]

The generated applications accept --debug, which starts them with --ui-debug
instead of --ui: the custom UI is shown along with the score editor window.
For the wasm bundle, use the ?debug URL parameter instead.

EOF
    exit 0
}

# Platform scripts run from other directories, so file options are made absolute here.
abs_path() { if [[ -z "$1" || "$1" == /* ]]; then printf '%s' "$1"; else printf '%s/%s' "$PWD" "$1"; fi; }

# Parse command line arguments
while [[ $# -gt 0 ]]; do
    case $1 in
        --qml)
            if [[ -f "$2" ]]; then
                QML_FILES+=("$(cd "$(dirname "$2")" && pwd)/$(basename "$2")")
            elif [[ -d "$2" ]]; then
                QML_DIRS+=("$(cd "$2" && pwd)")
            else
                echo "Error: QML path does not exist: $2"
                exit 1
            fi
            shift 2
            ;;
        --score)
            SCORE_FILE="$2"
            if [[ ! -f "$SCORE_FILE" ]]; then
                echo "Error: Score file does not exist: $SCORE_FILE"
                exit 1
            fi
            # Convert to absolute path
            SCORE_FILE="$(cd "$(dirname "$SCORE_FILE")" && pwd)/$(basename "$SCORE_FILE")"
            shift 2
            ;;
        --output)
            OUTPUT_DIR="$2"
            shift 2
            ;;
        --name)
            APP_NAME="$2"
            shift 2
            ;;
        --app-name)
            APP_NAME="$2"
            shift 2
            ;;
        --app-environment)
            APP_ENVIRONMENT="$(abs_path "$2")"
            if [[ ! -f "$APP_ENVIRONMENT" ]]; then
                echo "Error: environment file does not exist: $2"
                exit 1
            fi
            shift 2
            ;;
        --app-info-plist)
            APP_INFO_PLIST="$(abs_path "$2")"
            if [[ ! -f "$APP_INFO_PLIST" ]]; then
                echo "Error: Info.plist file does not exist: $2"
                exit 1
            fi
            shift 2
            ;;
        --gstreamer)
            APP_GSTREAMER="$(abs_path "$2")"
            if [[ ! -d "$APP_GSTREAMER/lib/gstreamer-1.0" ]]; then
                echo "Error: not a GStreamer runtime (no lib/gstreamer-1.0): $2"
                exit 1
            fi
            shift 2
            ;;
        --app-organization)
            APP_ORGANIZATION="$2"
            shift 2
            ;;
        --app-domain)
            APP_DOMAIN="$2"
            shift 2
            ;;
        --app-identifier)
            APP_IDENTIFIER="$2"
            shift 2
            ;;
        --app-description)
            APP_DESCRIPTION="$2"
            shift 2
            ;;
        --app-copyright)
            APP_COPYRIGHT="$2"
            shift 2
            ;;
        --app-version)
            APP_VERSION="$2"
            shift 2
            ;;
        --app-appdata-xml)
            APP_APPDATA_XML="$(abs_path "$2")"
            shift 2
            ;;
        --app-ico)
            APP_ICON_ICO="$(abs_path "$2")"
            shift 2
            ;;
        --app-icns)
            APP_ICON_ICNS="$(abs_path "$2")"
            shift 2
            ;;
        --app-png)
            APP_ICON_PNG="$(abs_path "$2")"
            shift 2
            ;;
        --app-qrc)
            APP_QRC="$(abs_path "$2")"
            shift 2
            ;;
        --autoplay)
            AUTOPLAY="--autoplay"
            shift 1
            ;;
        --release)
            RELEASE_TAG="$2"
            shift 2
            ;;
        --platform)
            PLATFORMS+=("$2")
            shift 2
            ;;
        --local-installer)
            LOCAL_INSTALLER="$2"
            if [[ ! -e "$LOCAL_INSTALLER" ]]; then
                echo "Error: Local installer does not exist: $LOCAL_INSTALLER"
                exit 1
            fi
            # Convert to absolute path
            LOCAL_INSTALLER="$(cd "$(dirname "$LOCAL_INSTALLER")" && pwd)/$(basename "$LOCAL_INSTALLER")"
            shift 2
            ;;
        --help)
            show_help
            ;;
        *)
            echo "Unknown option: $1"
            show_help
            ;;
    esac
done

# Validate required arguments
if [[ ${#QML_FILES[@]} -eq 0 && ${#QML_DIRS[@]} -eq 0 ]]; then
    echo "Error: At least one --qml argument is required"
    show_help
fi

if [[ -z "$OUTPUT_DIR" ]]; then
    echo "Error: --output argument is required"
    show_help
fi

if [[ -z "$APP_NAME" ]]; then
    echo "Error: --name argument is required"
    show_help
fi

# Replace special characters with dashes in the name
APP_NAME_SAFE=$(echo "$APP_NAME" | sed -E 's/[^a-zA-Z0-9]+/-/g')

# Find the main QML file (first .qml file specified)
MAIN_QML=""
for qml in "${QML_FILES[@]+"${QML_FILES[@]}"}"; do
    if [[ "$qml" == *.qml ]]; then
        MAIN_QML="$(basename "$qml")"
        break
    fi
done

if [[ -z "$MAIN_QML" ]]; then
    # Try to find a .qml file in directories
    for dir in "${QML_DIRS[@]+"${QML_DIRS[@]}"}"; do
        found=$(find "$dir" -maxdepth 1 -name "*.qml" | head -n 1)
        if [[ -n "$found" ]]; then
            MAIN_QML="$(basename "$found")"
            break
        fi
    done
fi

if [[ -z "$MAIN_QML" ]]; then
    echo "Error: Could not find a .qml file to use as main UI"
    exit 1
fi

# Set score basename if score file is provided
if [[ -n "$SCORE_FILE" ]]; then
    SCORE_BASENAME="$(basename "$SCORE_FILE")"
else
    SCORE_BASENAME=""
fi

# Detect current platform if none specified
if [[ ${#PLATFORMS[@]} -eq 0 ]]; then
    case "$(uname -s)" in
        Linux)
            case "$(uname -m)" in
                x86_64) PLATFORMS+=("linux-x86_64") ;;
                aarch64|arm64) PLATFORMS+=("linux-aarch64") ;;
                *) echo "Error: Unsupported architecture: $(uname -m)"; exit 1 ;;
            esac
            ;;
        Darwin)
            case "$(uname -m)" in
                x86_64) PLATFORMS+=("macos-intel") ;;
                arm64) PLATFORMS+=("macos-arm") ;;
                *) echo "Error: Unsupported architecture: $(uname -m)"; exit 1 ;;
            esac
            ;;
        MINGW*|MSYS*|CYGWIN*)
            case "$(uname -m)" in
                aarch64|arm64) PLATFORMS+=("windows-arm64") ;;
                *) PLATFORMS+=("windows") ;;
            esac
            ;;
        *)
            echo "Error: Unsupported platform: $(uname -s)"
            exit 1
            ;;
    esac
fi

# Check the icon for every platform we are about to build, before doing any work.
# A missing icon used to be silently ignored: the branded app then kept whatever
# the base ossia score package carried, so it shipped with score's icon and
# score's name in the launcher. That is never what the caller meant, and it is
# invisible until someone looks at a taskbar, so refuse to build instead.
icon_for_platform() {
    case "$1" in
        linux-*)           echo "--app-png|$APP_ICON_PNG"  ;;
        macos-*)           echo "--app-icns|$APP_ICON_ICNS" ;;
        windows|windows-*) echo "--app-ico|$APP_ICON_ICO"  ;;
        *)                 echo ""                          ;;  # wasm has no icon
    esac
}

icon_errors=0
for platform in "${PLATFORMS[@]}"; do
    spec="$(icon_for_platform "$platform")"
    [[ -z "$spec" ]] && continue
    flag="${spec%%|*}"
    path="${spec#*|}"
    if [[ -z "$path" ]]; then
        echo "Error: $platform needs an icon: pass $flag <file>" >&2
        icon_errors=1
    elif [[ ! -f "$path" ]]; then
        echo "Error: $flag: not a file: $path" >&2
        icon_errors=1
    fi
done
if [[ "$icon_errors" != 0 ]]; then
    if [[ "${SCORE_ALLOW_DEFAULT_ICON:-0}" = 1 ]]; then
        echo "Warning: SCORE_ALLOW_DEFAULT_ICON=1, the app will carry ossia score's icon" >&2
    else
        echo "Set SCORE_ALLOW_DEFAULT_ICON=1 to build anyway, with score's icon." >&2
        exit 1
    fi
fi

# Create output directory
mkdir -p "$OUTPUT_DIR"
OUTPUT_DIR="$(cd "$OUTPUT_DIR" && pwd)"

echo "========================================="
echo "ossia score Custom App Builder"
echo "========================================="
echo "App Name:       $APP_NAME"
echo "Main QML:       $MAIN_QML"
if [[ -n "$SCORE_BASENAME" ]]; then
    echo "Score File:     $SCORE_BASENAME"
else
    echo "Score File:     (none)"
fi
if [[ -n "$LOCAL_INSTALLER" ]]; then
    echo "Source:         Local installer ($(basename "$LOCAL_INSTALLER"))"
else
    echo "Release:        $RELEASE_TAG"
fi
echo "Output Dir:     $OUTPUT_DIR"
echo "Platforms:      ${PLATFORMS[*]}"
echo "Icon (ico):     ${APP_ICON_ICO:-(none)}"
echo "Icon (icns):    ${APP_ICON_ICNS:-(none)}"
echo "Icon (png):     ${APP_ICON_PNG:-(none)}"
echo "========================================="
echo

# Create a temporary working directory
WORK_DIR="$(mktemp -d)"
trap "rm -rf '$WORK_DIR'" EXIT

# Export variables for platform scripts
export APP_NAME
export APP_NAME_SAFE
export APP_APPDATA_XML
export APP_COPYRIGHT
export APP_DESCRIPTION
export APP_ORGANIZATION
export APP_DOMAIN
APP_ENVIRONMENT_BASE="$APP_ENVIRONMENT"
export APP_ENVIRONMENT
export APP_IDENTIFIER
export APP_INFO_PLIST
export APP_GSTREAMER
export APP_ICON_ICO
export APP_ICON_ICNS
export APP_ICON_PNG
export APP_QRC
export APP_VERSION
export AUTOPLAY
export MAIN_QML
export SCORE_SOURCE_DIR
export SCORE_FILE
export SCORE_BASENAME
export OUTPUT_DIR
export RELEASE_TAG
export LOCAL_INSTALLER
export WORK_DIR
export SCRIPT_DIR
export SCORE_SOURCE_DIR

# Build for each platform
for platform in "${PLATFORMS[@]}"; do
    echo
    echo "Building for platform: $platform"
    echo "--------------------------------------"

    # An app can need a different environment per OS -- e.g. a graphics backend that
    # only exists on some of them. If <env>.<os> sits next to the file given to
    # --app-environment, append it so it can override the shared settings. The Windows
    # launcher parses the result as plain KEY=VALUE, so shell conditionals inside one
    # file are not an option.
    APP_ENVIRONMENT="$APP_ENVIRONMENT_BASE"
    if [[ -n "$APP_ENVIRONMENT_BASE" ]]; then
        case "$platform" in
            linux-*)  _env_os=linux   ;;
            macos-*)  _env_os=macos   ;;
            windows|windows-*) _env_os=windows ;;
            *)        _env_os=""      ;;
        esac
        if [[ -n "$_env_os" && -f "$APP_ENVIRONMENT_BASE.$_env_os" ]]; then
            APP_ENVIRONMENT="$(mktemp)"
            cat "$APP_ENVIRONMENT_BASE" "$APP_ENVIRONMENT_BASE.$_env_os" > "$APP_ENVIRONMENT"
            echo "  environment: base + $(basename "$APP_ENVIRONMENT_BASE.$_env_os")"
        fi
    fi
    export APP_ENVIRONMENT

    case "$platform" in
        linux-x86_64|linux-aarch64)
            "$SCRIPT_DIR/create-app-linux.sh" "$platform" "${QML_FILES[@]+"${QML_FILES[@]}"}" "${QML_DIRS[@]+"${QML_DIRS[@]}"}"
            ;;
        macos-intel|macos-arm)
            "$SCRIPT_DIR/create-app-macos.sh" "$platform" "${QML_FILES[@]+"${QML_FILES[@]}"}" "${QML_DIRS[@]+"${QML_DIRS[@]}"}"
            ;;
        windows|windows-arm64)
            "$SCRIPT_DIR/create-app-windows.sh" "$platform" "${QML_FILES[@]+"${QML_FILES[@]}"}" "${QML_DIRS[@]+"${QML_DIRS[@]}"}"
            ;;
        wasm)
            "$SCRIPT_DIR/create-app-wasm.sh" "$platform" "${QML_FILES[@]+"${QML_FILES[@]}"}" "${QML_DIRS[@]+"${QML_DIRS[@]}"}"
            ;;
        *)
            echo "Error: Unknown platform: $platform"
            exit 1
            ;;
    esac

    echo "✓ Completed $platform"
done

echo
echo "========================================="
echo "All packages created successfully!"
echo "Output directory: $OUTPUT_DIR"
echo "========================================="
