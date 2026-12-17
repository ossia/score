project(score_plugin_pd LANGUAGES CXX)

if(MSVC)
  # On MSVC this needs winpthread. Since MSVC is just there for the occasional testing
  # and not for releases... "patches accepted"
  return()
endif()

if(SCORE_FAST_DEV_BUILD)
  return()
endif()

set(LIBPD_STATIC ON CACHE INTERNAL "")
set(LIBPD_SHARED OFF CACHE INTERNAL "")
set(PD_MULTI ON CACHE INTERNAL "")
if(WIN32)
    set(PD_DEFINE_EXTERN extern CACHE INTERNAL "")
endif()
set(CMAKE_C_VISIBILITY_PRESET "hidden")
# Externals free() and realloc() getbytes() memory with the C library's
# allocator: with SCORE_ALLOCATOR=snmalloc libpd is inside the executable, so
# getbytes() must allocate with that one (pure-data's m_memory.c).
if(SCORE_ALLOCATOR STREQUAL "snmalloc")
  set(PD_SYSTEM_ALLOCATOR ON CACHE INTERNAL "")
endif()

include("${3RDPARTY_FOLDER}/libpd.cmake")

if(NOT ((TARGET libpd_static) OR (TARGET libpd)))
  message("Problem occurring when building libpd")
  return()
endif()

score_register_license(libpd URL "https://github.com/libpd/libpd" FILES "${3RDPARTY_FOLDER}/libpd/LICENSE.txt")
score_register_license("Pure Data" URL "http://msp.ucsd.edu/software.html" FILES "${3RDPARTY_FOLDER}/libpd/pure-data/LICENSE.txt")

score_common_setup()

# Packages
# Files & main target
set(HDRS
  "${CMAKE_CURRENT_SOURCE_DIR}/Pd/PdProcess.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Pd/PdLayer.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Pd/PdMetadata.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Pd/PdLibrary.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Pd/PdFactory.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Pd/Commands/PdCommandFactory.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Pd/Commands/EditPd.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Pd/Executor/PdExecutor.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Pd/Inspector/PdInspectorWidget.hpp"

  "${CMAKE_CURRENT_SOURCE_DIR}/score_plugin_pd.hpp"
)

set(SRCS
  "${CMAKE_CURRENT_SOURCE_DIR}/Pd/PdProcess.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Pd/Commands/PdCommandFactory.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Pd/Executor/PdExecutor.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Pd/Inspector/PdInspectorWidget.cpp"

  "${CMAKE_CURRENT_SOURCE_DIR}/score_plugin_pd.cpp"
)

add_library(${PROJECT_NAME} ${SRCS} ${HDRS})

score_generate_command_list_file(${PROJECT_NAME} "${HDRS}")
target_include_directories(${PROJECT_NAME}
  PRIVATE
  "${3RDPARTY_FOLDER}/libpd/libpd_wrapper"
  "${3RDPARTY_FOLDER}/libpd/pure-data/src"
)
target_link_libraries(${PROJECT_NAME}
  PUBLIC
    score_plugin_engine
    score_plugin_scenario)

if(TARGET libpd_static)
  target_link_libraries(${PROJECT_NAME} PUBLIC libpd_static)
else()
  target_link_libraries(${PROJECT_NAME} PUBLIC libpd)
endif()
setup_score_plugin(${PROJECT_NAME})


# setup_score_tests(Tests)

# Pd externals free() and realloc() memory from getbytes(); with
# SCORE_ALLOCATOR=snmalloc libpd is inside the executable, and getbytes()
# must still allocate with the C library's allocator.
if(SCORE_TESTING AND SCORE_ALLOCATOR STREQUAL "snmalloc" AND TARGET libpd_static)
  add_library(score_test_pd_external MODULE Tests/PdExternalFixture.c)
  set_target_properties(score_test_pd_external PROPERTIES FOLDER "Tests")
  score_add_test(test_pd_external_memory
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/Tests/PdExternalMemoryTest.cpp"
    STANDALONE
    LIBS libpd_static ${CMAKE_DL_LIBS})
  score_target_use_allocator(test_pd_external_memory)
  if(WIN32)
    target_include_directories(test_pd_external_memory PRIVATE "${SCORE_ROOT_SOURCE_DIR}/src/lib")
  endif()
  target_compile_definitions(test_pd_external_memory PRIVATE
    "SCORE_TEST_PD_EXTERNAL=\"$<TARGET_FILE:score_test_pd_external>\"")
  add_dependencies(test_pd_external_memory score_test_pd_external)
endif()
