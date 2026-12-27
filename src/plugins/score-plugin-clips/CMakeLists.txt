project(score_plugin_clips LANGUAGES CXX)

score_common_setup()

set(HDRS
    Clips/ClipGraphs.hpp
    Clips/ClipLine.hpp
    Clips/ClipModel.hpp
    Clips/FadeLine.hpp
    Clips/Commands/ClipCommands.hpp
    Clips/Commands/ClipResizer.hpp
    Clips/Commands/CommandFactory.hpp
    Clips/Commands/DropContent.hpp
    Clips/Commands/Edit.hpp
    Clips/Commands/Forwarding.hpp
    Clips/Commands/OngoingEdit.hpp
    Clips/Commands/Operations.hpp
    Clips/Commands/TrackPresetFactory.hpp
    Clips/Commands/Triggers.hpp
    Clips/ClipPorts.hpp
    Clips/ClipRow.hpp
    Clips/Execution/ClipComponent.hpp
    Clips/Execution/ClipFade.hpp
    Clips/Execution/ClipInputs.hpp
    Clips/Execution/EndsComponent.hpp
    Clips/Execution/TrackComponent.hpp
    Clips/Inspector/ClipInspector.hpp
    Clips/Inspector/ClipsInspector.hpp
    Clips/Inspector/VolumeSpinBox.hpp
    Clips/Recording/TrackTakes.hpp
    Clips/Settings/ClipsSettings.hpp
    Clips/Thumbnail.hpp
    Clips/Track/Copy.hpp
    Clips/Track/Drop.hpp
    Clips/Track/Metadata.hpp
    Clips/Track/Rows.hpp
    Clips/Track/TrackClip.hpp
    Clips/Track/TrackColor.hpp
    Clips/Track/TrackLayer.hpp
    Clips/Track/TrackModel.hpp
    Clips/Track/TrackPresenter.hpp
    Clips/Track/TrackView.hpp

    score_plugin_clips.hpp
)
set(SRCS
    Clips/ClipGraphs.cpp
    Clips/ClipLine.cpp
    Clips/ClipModel.cpp
    Clips/FadeLine.cpp
    Clips/Commands/ClipCommands.cpp
    Clips/Commands/ClipResizer.cpp
    Clips/Commands/CommandFactory.cpp
    Clips/Commands/DropContent.cpp
    Clips/Commands/Edit.cpp
    Clips/Commands/Forwarding.cpp
    Clips/Commands/OngoingEdit.cpp
    Clips/Commands/Operations.cpp
    Clips/Commands/TrackPresetFactory.cpp
    Clips/Commands/Triggers.cpp
    Clips/ClipPorts.cpp
    Clips/ClipRow.cpp
    Clips/Execution/ClipComponent.cpp
    Clips/Execution/ClipFade.cpp
    Clips/Execution/ClipInputs.cpp
    Clips/Execution/EndsComponent.cpp
    Clips/Execution/TrackComponent.cpp
    Clips/Inspector/ClipInspector.cpp
    Clips/Inspector/VolumeSpinBox.cpp
    Clips/Recording/TrackTakes.cpp
    Clips/Settings/ClipsSettings.cpp
    Clips/Thumbnail.cpp
    Clips/Track/Copy.cpp
    Clips/Track/Drop.cpp
    Clips/Track/Rows.cpp
    Clips/Track/TrackClip.cpp
    Clips/Track/TrackColor.cpp
    Clips/Track/TrackLayer.cpp
    Clips/Track/TrackModel.cpp
    Clips/Track/TrackPresenter.cpp
    Clips/Track/TrackView.cpp

    score_plugin_clips.cpp
)

score_generate_command_list_file(${PROJECT_NAME} "${HDRS}")

add_library(${PROJECT_NAME} ${SRCS} ${HDRS})
target_link_libraries(${PROJECT_NAME} PUBLIC score_plugin_scenario score_plugin_engine score_plugin_nodal)
setup_score_plugin(${PROJECT_NAME})
