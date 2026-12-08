#!/bin/bash -e
export BUILD_FOLDER="${BUILD_FOLDER:-/tmp/build}"
export SOURCE_FOLDER="$PWD"
export OSSIA_SDK="/opt/ossia-sdk-${CPU_ARCH}"

if [[ -z "${SCORE_EXTRA_CMAKE_ARGS-}" ]]; then
   export SCORE_EXTRA_CMAKE_ARGS=
fi

if [[ -z "${SCORE_CMAKE_CACHE-}" ]]; then
   export SCORE_CMAKE_CACHE=
fi

# GitHub's arm runners: 4 cores, 16 GB. See SCORE_HEAVY_COMPILE_JOBS in CMakeLists.txt.
MEM_GB=$(( $(awk '/^MemTotal:/ {print $2}' /proc/meminfo) / 1048576 ))
if (( MEM_GB < 24 )); then
  export SCORE_EXTRA_CMAKE_ARGS="-DSCORE_COMPILE_JOBS=3 -DSCORE_HEAVY_COMPILE_JOBS=2 $SCORE_EXTRA_CMAKE_ARGS"
fi

# /tmp/build persists across ephemeral runs on a self-hosted host; a stale
# CMakeCache (e.g. BOOST_ROOT pointing at a since-wiped download) breaks the
# reconfigure. Start clean -- sccache still caches the actual compilation.
rm -rf "$BUILD_FOLDER"
mkdir -p $BUILD_FOLDER
ln -sfn $BUILD_FOLDER build
(
  cd cmake/Deployment/Linux/AppImage/
  docker build \
  --build-arg CPU_ARCH="${CPU_ARCH}" \
  -f Dockerfile.llvm \
  -t ossia/score-package-linux \
  .
)

# Optional resource caps for the build container; unset means no limit.
# CMAKE_BUILD_PARALLEL_LEVEL: number of parallel compile jobs.
# DOCKER_MEMORY (e.g. 24g): hard memory cap, swap included.
DOCKER_RUN_ARGS=()
if [[ -n "${CMAKE_BUILD_PARALLEL_LEVEL-}" ]]; then
  DOCKER_RUN_ARGS+=(-e CMAKE_BUILD_PARALLEL_LEVEL="$CMAKE_BUILD_PARALLEL_LEVEL")
fi
if [[ -n "${DOCKER_MEMORY-}" ]]; then
  DOCKER_RUN_ARGS+=(--memory="$DOCKER_MEMORY" --memory-swap="$DOCKER_MEMORY")
fi

docker run \
"${DOCKER_RUN_ARGS[@]}" \
-v "$SOURCE_FOLDER/cmake/Deployment/Linux/AppImage/Recipe.llvm:/Recipe" \
-e TOOLCHAIN=appimage \
-e TAG="$GITTAGNOV" \
-e OSSIA_SDK="$OSSIA_SDK" \
-e CPU_ARCH="$CPU_ARCH" \
-e SCORE_EXTRA_CMAKE_ARGS="$SCORE_EXTRA_CMAKE_ARGS" \
-e SCORE_CMAKE_CACHE="$SCORE_CMAKE_CACHE" \
--mount type=bind,source="$PWD/$OSSIA_SDK",target=$OSSIA_SDK \
--mount type=bind,source="$SOURCE_FOLDER",target=/score \
--mount type=bind,source="$BUILD_FOLDER",target=/build \
ossia/score-package-linux \
/bin/bash /Recipe

if [[ ! -f "$BUILD_FOLDER/score.AppDir/usr/bin/ossia-score" ]]; then
  echo "Build failure, ossia-score main binary missing ! "
  exit 1
fi

# Under rootful docker the build output is root-owned, and a container is how to
# take it back without sudo, which the self-hosted runner user is not granted.
# Under rootless docker it is already ours, and a chown from inside the container
# would map uid>=1 to a subuid and hand the files away instead.
if [[ ! -w "$BUILD_FOLDER/score.AppDir" ]]; then
  docker run --rm -v "$BUILD_FOLDER":/build_folder alpine \
    chown -R "$(id -u):$(id -g)" /build_folder
fi


# appimagetool is an AppImage itself and the self-hosted host has no FUSE.
# Overridable, for a caller that does want FUSE.
export APPIMAGE_EXTRACT_AND_RUN="${APPIMAGE_EXTRACT_AND_RUN:-1}"

wget -nv "https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-${CPU_ARCH}.AppImage"
chmod a+x appimagetool-${CPU_ARCH}.AppImage

wget -nv "https://github.com/AppImage/type2-runtime/releases/download/continuous/runtime-${CPU_ARCH}"
chmod a+x runtime-${CPU_ARCH}

cp "$SOURCE_FOLDER/cmake/Deployment/Linux/AppImage/AppRun" build/score.AppDir/
cp "$SOURCE_FOLDER/cmake/Deployment/Linux/AppImage/ossia-score.desktop" build/score.AppDir/
sed -i "s/x86_64/$CPU_ARCH/" build/score.AppDir/ossia-score.desktop
sed -i "s/3.0.0/$GITTAGNOV/" build/score.AppDir/ossia-score.desktop
cp "$SOURCE_FOLDER/src/lib/resources/ossia-score.png" build/score.AppDir/
cp "$SOURCE_FOLDER/src/lib/resources/ossia-score.png" build/score.AppDir/.DirIcon

./appimagetool-${CPU_ARCH}.AppImage -n "$BUILD_FOLDER/score.AppDir" "Score.AppImage" --runtime-file runtime-${CPU_ARCH}

if [[ ! -f "Score.AppImage" ]]; then
  echo "Build failure, Score.AppImage could not be created"
  exit 1
fi

chmod a+rwx Score.AppImage
(
  cd $BUILD_FOLDER/SDK
  zip -r -q -9 $SOURCE_FOLDER/linux-sdk.zip usr
)
