project(score_plugin_nodal LANGUAGES CXX)

# General initialization
score_common_setup()

# Source files
set(HDRS
    Nodal/Executor.hpp
    Nodal/Metadata.hpp
    Nodal/GraphName.hpp
    Nodal/Mix.hpp
    Nodal/Ports.hpp
    Nodal/PortsBlock.hpp
    Nodal/PortsItem.hpp
    Nodal/PortsUpdate.hpp
    Nodal/Propagation.hpp
    Nodal/Process.hpp
    Nodal/SavedEnum.hpp
    Nodal/Layer.hpp

    EffectSequencer/DroppedEffect.hpp
    EffectSequencer/Inspector.hpp
    EffectSequencer/Lane.hpp
    EffectSequencer/LaneChain.hpp
    EffectSequencer/LaneSeam.hpp
    EffectSequencer/LaneDrop.hpp
    EffectSequencer/LibraryPreset.hpp
    EffectSequencer/Model.hpp
    EffectSequencer/Execution.hpp
    EffectSequencer/View.hpp
    EffectSequencer/Presenter.hpp
    EffectSequencer/Layer.hpp
    EffectSequencer/Commands/CommandFactory.hpp
    EffectSequencer/Commands/EffectSequencerCommands.hpp

    NoteRack/Pad.hpp
    NoteRack/PadEvents.hpp
    NoteRack/PadPorts.hpp
    NoteRack/Outlets.hpp
    NoteRack/Process.hpp
    NoteRack/Execution.hpp
    NoteRack/FilePicture.hpp
    NoteRack/Layer.hpp
    NoteRack/PadDrop.hpp
    NoteRack/Presenter.hpp
    NoteRack/Sampler.hpp
    NoteRack/View.hpp
    NoteRack/Commands/NoteRackCommands.hpp

    score_plugin_nodal.hpp
)
set(SRCS
    Nodal/Executor.cpp
    Nodal/GraphName.cpp
    Nodal/Mix.cpp
    Nodal/Ports.cpp
    Nodal/PortsBlock.cpp
    Nodal/PortsItem.cpp
    Nodal/Process.cpp
    Nodal/Propagation.cpp

    EffectSequencer/DroppedEffect.cpp
    EffectSequencer/Inspector.cpp
    EffectSequencer/LaneSeam.cpp
    EffectSequencer/LaneDrop.cpp
    EffectSequencer/LibraryPreset.cpp
    EffectSequencer/Model.cpp
    EffectSequencer/Execution.cpp
    EffectSequencer/View.cpp
    EffectSequencer/Presenter.cpp
    EffectSequencer/Commands/EffectSequencerCommands.cpp

    NoteRack/PadEvents.cpp
    NoteRack/PadPorts.cpp
    NoteRack/Outlets.cpp
    NoteRack/Process.cpp
    NoteRack/Execution.cpp
    NoteRack/FilePicture.cpp
    NoteRack/PadDrop.cpp
    NoteRack/Presenter.cpp
    NoteRack/Sampler.cpp
    NoteRack/View.cpp
    NoteRack/Commands/NoteRackCommands.cpp

    score_plugin_nodal.cpp
)


# Creation of the library
add_library(${PROJECT_NAME} ${SRCS} ${HDRS})
score_generate_command_list_file(${PROJECT_NAME} "${HDRS}")

# Link
target_link_libraries(${PROJECT_NAME} PUBLIC score_plugin_scenario score_plugin_engine)
if(TARGET score_plugin_media)
  target_link_libraries(${PROJECT_NAME} PRIVATE score_plugin_media)
  target_compile_definitions(${PROJECT_NAME} PRIVATE SCORE_HAS_MEDIA)
endif()

# Target-specific options
setup_score_plugin(${PROJECT_NAME})
