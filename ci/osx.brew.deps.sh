#!/bin/bash -eux

export HOMEBREW_NO_AUTO_UPDATE=1

# brew failures are tolerated; the add-on checkout below is not.
(
  set +e
  brew update && (brew list cmake || brew install cmake)
  brew install ninja qt boost ffmpeg@7 fftw portaudio jack sdl lv2 lilv suil freetype zstd
  brew uninstall --ignore-dependencies qt@5
  true
)

source ci/common.deps.sh MACOS

echo PKG_CONFIG_PATH="/opt/homebrew/opt/ffmpeg@7/lib/pkgconfig" >> "$GITHUB_ENV"