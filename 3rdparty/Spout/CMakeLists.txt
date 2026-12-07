cmake_minimum_required(VERSION 3.17)
project(Spout 
	LANGUAGES CXX 
	VERSION 2.0
	HOMEPAGE_URL https://spout.zeal.co
)

if(NOT WIN32)
  message(STATUS "Spout is not supported outside of MS Windows")
  return()
endif()

set(CMAKE_INCLUDE_CURRENT_DIRS ON)

add_library(Spout
  Spout.h
  SpoutCommon.h
  SpoutCopy.h
  SpoutDirectX.h
  SpoutFrameCount.h
  SpoutGL.h
  SpoutGLextensions.h
  SpoutReceiver.h
  SpoutSender.h
  SpoutSenderNames.h
  SpoutSharedMemory.h
  SpoutUtils.h
  Spout.cpp
  SpoutCopy.cpp
  SpoutDirectX.cpp
  SpoutFrameCount.cpp
  SpoutGL.cpp
  SpoutGLextensions.cpp
  SpoutReceiver.cpp
  SpoutSender.cpp
  SpoutSenderNames.cpp
  SpoutSharedMemory.cpp
  SpoutUtils.cpp
)

if(MSVC)
  set_target_properties(Spout PROPERTIES UNITY_BUILD 0)
  target_compile_options(Spout PRIVATE /arch:AVX2)
else()
  if(NOT "${CMAKE_CXX_FLAGS}" MATCHES ".*avx.*")
    target_compile_options(Spout PRIVATE -mavx2)
  endif()
endif()

get_target_property(_spout_type Spout TYPE)
if(_spout_type STREQUAL "SHARED_LIBRARY")
  target_compile_definitions(Spout
    PRIVATE
      SPOUT_BUILD_DLL
      SPOUTSDK_EXPORTS
  )
endif()

target_link_libraries(Spout
  PRIVATE
    opengl32
    kernel32
    user32
    gdi32
    winspool
    comdlg32
    advapi32
    shell32
    ole32
    oleaut32
    uuid
    odbc32
    odbccp32
    d3d9
    d3d11
    DXGI
    shlwapi
    Version
    # SpoutFrameCount.cpp calls timeGetDevCaps/timeBeginPeriod/timeEndPeriod.
    # SpoutFrameCount.h asks for the import with `#pragma comment(lib,
    # "winmm.lib")`, which only MSVC honours -- clang/lld on mingw ignores it
    # and the link fails with three undefined symbols. Every other library in
    # that pragma family (shlwapi, Shell32, Advapi32, Version) is already
    # listed here; winmm was the one missed.
    winmm
)
