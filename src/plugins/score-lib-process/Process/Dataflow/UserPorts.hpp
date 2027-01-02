#pragma once
#include <Process/Dataflow/PortType.hpp>

#include <QString>

#include <score_lib_process_export.h>

namespace Process
{
//! "Audio", "MIDI", "Value", "Texture", "Geometry"
SCORE_LIB_PROCESS_EXPORT QString portTypeKey(PortType type);
}
