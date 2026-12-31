# Included by 3rdparty/zstd.cmake. A directory of its own because find_package
# imports every library a zstd package ships -- zstd::libzstd_shared and
# zstd::libzstd_static on Debian, Ubuntu, Homebrew, MSYS2, FreeBSD -- and
# 3rdparty/spz links zstd::libzstd_static whenever it can see it. Imported
# here, they stay in this directory, and only the one picked is made global.
# Unless a toolchain or the command line makes every imported target global:
# not in here.
set(CMAKE_FIND_PACKAGE_TARGETS_GLOBAL OFF)

if(OSSIA_SDK)
  # Release builds: the SDK's zstd and nothing else, not a system or Homebrew
  # one that the package would then depend on.
  find_package(zstd 1.4 CONFIG QUIET
    PATHS "${OSSIA_SDK}/sysroot"
    NO_DEFAULT_PATH CMAKE_FIND_ROOT_PATH_BOTH)
else()
  find_package(zstd 1.4 CONFIG QUIET)
endif()

set(_picked)
if(zstd_FOUND)
  # The shared library when the package has one: in a build with dynamic
  # plug-ins, a static zstd would be one copy per plug-in.
  foreach(_t zstd::libzstd_shared zstd::libzstd_static)
    if(TARGET ${_t})
      set(_picked ${_t})
      break()
    endif()
  endforeach()
endif()

if(NOT _picked AND NOT OSSIA_SDK)
  # Debian before bookworm, Ubuntu before 24.04, Alpine, and zstd's own
  # Makefile or Meson builds (the Flatpak runtimes) install no CMake
  # config, only libzstd.pc.
  find_package(PkgConfig QUIET)
  if(PKG_CONFIG_FOUND)
    pkg_check_modules(ZSTD QUIET IMPORTED_TARGET libzstd>=1.4)
    if(ZSTD_FOUND)
      # Named as spz expects it. Not an ALIAS: spz makes an alias of it.
      add_library(zstd::libzstd_shared INTERFACE IMPORTED GLOBAL)
      target_link_libraries(zstd::libzstd_shared INTERFACE PkgConfig::ZSTD)
      set_property(TARGET PkgConfig::ZSTD PROPERTY IMPORTED_GLOBAL TRUE)
      set(_picked zstd::libzstd_shared)
    endif()
  endif()
endif()

if(NOT _picked)
  if(OSSIA_SDK)
    message(FATAL_ERROR
      "zstd: the SDK in ${OSSIA_SDK} ships no zstd (no zstdConfig.cmake under "
      "${OSSIA_SDK}/sysroot). A build with OSSIA_SDK links the SDK's zstd, "
      "never a system one: use an SDK that ships it.")
  else()
    message(FATAL_ERROR
      "zstd 1.4 or newer was not found. Install its development package: "
      "libzstd-dev (Debian, Ubuntu), libzstd-devel (Fedora, openSUSE), "
      "zstd (Arch Linux, Homebrew, FreeBSD, Nix), zstd-dev (Alpine), "
      "mingw-w64-<arch>-zstd (MSYS2), "
      "or set CMAKE_PREFIX_PATH to the prefix of a zstd install.")
  endif()
endif()

set_property(TARGET ${_picked} PROPERTY IMPORTED_GLOBAL TRUE)
set_property(GLOBAL PROPERTY SCORE_ZSTD_TARGET ${_picked})
set_property(GLOBAL PROPERTY SCORE_ZSTD_PKGCONFIG_INCLUDE_DIRS ${ZSTD_INCLUDE_DIRS} ${ZSTD_INCLUDEDIR})
