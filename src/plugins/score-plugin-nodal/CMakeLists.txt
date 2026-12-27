project(score_plugin_nodal LANGUAGES CXX)

# General initialization
score_common_setup()

# Source files
set(HDRS
    Nodal/Executor.hpp
    Nodal/Metadata.hpp
    Nodal/Mix.hpp
    Nodal/Ports.hpp
    Nodal/PortsBlock.hpp
    Nodal/PortsItem.hpp
    Nodal/PortsUpdate.hpp
    Nodal/Propagation.hpp
    Nodal/Process.hpp
    Nodal/SavedEnum.hpp
    Nodal/Layer.hpp



    score_plugin_nodal.hpp
)
set(SRCS
    Nodal/Executor.cpp
    Nodal/Mix.cpp
    Nodal/Ports.cpp
    Nodal/PortsBlock.cpp
    Nodal/PortsItem.cpp
    Nodal/Process.cpp
    Nodal/Propagation.cpp



    score_plugin_nodal.cpp
)


# Creation of the library
add_library(${PROJECT_NAME} ${SRCS} ${HDRS})
score_generate_command_list_file(${PROJECT_NAME} "${HDRS}")

# Link
target_link_libraries(${PROJECT_NAME} PUBLIC score_plugin_scenario score_plugin_engine)

# Target-specific options
setup_score_plugin(${PROJECT_NAME})
