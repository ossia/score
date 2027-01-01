include(ScoreTargetSetup)

### Generate files of commands ###
function(score_write_file FileName Content)
  if(EXISTS "${FileName}")
    file(READ "${FileName}" EXISTING_CONTENT)
    string(REGEX REPLACE ";" "\\\\;" EXISTING_CONTENT "${EXISTING_CONTENT}")
    if(NOT "${Content}" STREQUAL "${EXISTING_CONTENT}")
      file(WRITE "${FileName}" ${Content})
    endif()
  else()
    file(WRITE "${FileName}" ${Content})
  endif()
endfunction()

function(score_generate_command_list_file TheTarget Headers)
    # Initialize our lists
    set(commandNameList)
    set(commandFileList)

    # First look for the SCORE_COMMAND_DECL(...) ones
    foreach(sourceFile ${Headers})
        file(READ "${sourceFile}" fileContent)
        string(REGEX MATCHALL "SCORE_COMMAND_DECL\\([A-Za-z_0-9\,\:<>\r\n\t ]*\\(\\)[A-Za-z_0-9\,\"'\:<>\+\r\n\t ]*\\)"
               defaultCommands "${fileContent}")

        foreach(fileLine ${defaultCommands})
            string(REPLACE "\n" "" fileLine "${fileLine}")
            string(REPLACE "\r" "" fileLine "${fileLine}")
            string(STRIP ${fileLine} strippedLine)

            string(REPLACE "," ";" lineAsList ${strippedLine})
            list(GET lineAsList 1 commandName)
            string(STRIP ${commandName} strippedCommandName)
            list(APPEND commandNameList "${strippedCommandName}")
        endforeach()

        # If there are matching strings, we add the file to our include list
        list(LENGTH defaultCommands matchingLines)
        if(${matchingLines} GREATER 0)
            list(APPEND commandFileList "${sourceFile}")
        endif()


        # Then look for the SCORE_COMMAND_DECL_T(...) ones
        string(REGEX MATCHALL "SCORE_COMMAND_DECL_T\\([A-Za-z_0-9\,\:<>\+\r\n\t ]*\\)"
               templateCommands "${fileContent}")
        foreach(fileLine ${templateCommands})
            string(REPLACE "\n" "" fileLine "${fileLine}")
            string(REPLACE "\r" "" fileLine "${fileLine}")
            string(STRIP ${fileLine} strippedLine)

            string(REPLACE "SCORE_COMMAND_DECL_T(" "" filtered1 ${strippedLine})
            string(REPLACE ")" "" commandName ${filtered1})
            string(STRIP ${commandName} strippedCommandName)

            list(APPEND commandNameList "${strippedCommandName}")
        endforeach()

        list(LENGTH templateCommands matchingLines)
        if(${matchingLines} GREATER 0)
            list(APPEND commandFileList "${sourceFile}")
        endif()

    endforeach()

    # Generate a file with the list of includes
    set(finalCommandFileList)
    foreach(sourceFile ${commandFileList})
        string(REPLACE "${CMAKE_CURRENT_SOURCE_DIR}/" "" strippedSourceFile ${sourceFile})
        set(finalCommandFileList "${finalCommandFileList}#include <${strippedSourceFile}>\n")
    endforeach()

    score_write_file(
        "${CMAKE_CURRENT_BINARY_DIR}/${TheTarget}_commands_files.hpp"
        "${finalCommandFileList}"
        )

    # Generate a file with the list of types
    string(REPLACE ";" ", \n" commaSeparatedCommandList "${commandNameList}")
    score_write_file(
         "${CMAKE_CURRENT_BINARY_DIR}/${TheTarget}_commands.hpp"
         "${commaSeparatedCommandList}"
        )

endfunction()

function(score_write_static_plugins_header)
  set(SCORE_PLUGINS_FILE "${SCORE_ROOT_BINARY_DIR}/score_static_plugins.hpp")
  set(SCORE_PLUGINS_FILE_DATA "#pragma once\n")

  foreach(plugin ${SCORE_PLUGINS_LIST})
    string(APPEND SCORE_PLUGINS_FILE_DATA "#if __has_include(<${plugin}.hpp>)\n#include <${plugin}.hpp>\n#endif\n")
  endforeach()

  string(APPEND SCORE_PLUGINS_FILE_DATA "#include <core/application/ApplicationLocale.hpp>\n")
  string(APPEND SCORE_PLUGINS_FILE_DATA "#include <score/plugins/PluginInstances.hpp>\n")
  # MinimalApplication is header-only: inline keeps one registry per
  # executable, function-local plugin instances included.
  string(APPEND SCORE_PLUGINS_FILE_DATA "inline void score_init_static_plugins() {\n")
  string(APPEND SCORE_PLUGINS_FILE_DATA "  if(!score::staticPlugins().empty()) return\;\n")

  foreach(plugin ${SCORE_PLUGINS_LIST})
    string(APPEND SCORE_PLUGINS_FILE_DATA "#if __has_include(<${plugin}.hpp>)\n{ score::PluginLocaleGuard guard\; static ${plugin} p\; score::staticPlugins().push_back(&p)\; }\n#endif\n")
  endforeach()
  string(APPEND SCORE_PLUGINS_FILE_DATA "\n }\n")

  score_write_file("${SCORE_PLUGINS_FILE}" "${SCORE_PLUGINS_FILE_DATA}")
endfunction()

# Static plug-ins are interlinked through the global plugin registry: linking
# one plugin target leaves the other plugins' registration symbols unresolved,
# so a bare tester executable that links a plugin directly must link the whole
# list (minus score_plugin_jit, as score_add_test does for its
# GUI/APP targets). No-op on dynamic-plugin builds.
#
# Defer linking to the end of the top-level directory: a test declared under
# src/ must see plugins and addons configured after it.
function(score_link_plugins_for_static tgt)
  if(SCORE_STATIC_PLUGINS AND TARGET ${tgt})
    set_property(GLOBAL APPEND PROPERTY SCORE_STATIC_PLUGIN_TEST_TARGETS "${tgt}")
  endif()
endfunction()

function(_score_link_static_plugin_tests)
  get_property(_targets GLOBAL PROPERTY SCORE_STATIC_PLUGIN_TEST_TARGETS)
  list(REMOVE_DUPLICATES _targets)
  set(_static_plugins "${SCORE_PLUGINS_LIST}")
  list(REMOVE_ITEM _static_plugins score_plugin_jit)
  foreach(_target IN LISTS _targets)
    target_link_libraries(${_target} PRIVATE ${_static_plugins})
    if(MSVC)
      target_sources(${_target} PRIVATE "${PROJECT_SOURCE_DIR}/src/app/ChkstkMs.cpp")
    endif()
  endforeach()
endfunction()

### Adds tests ###
function(setup_score_tests TestFolder)
  if(NOT SCORE_DEPLOYMENT_BUILD AND NOT SCORE_STATIC_QT AND NOT IOS)
    add_subdirectory(${TestFolder})
  endif()
endfunction()
