#pragma once
#include <Process/Dataflow/Port.hpp>

#include <score_lib_process_export.h>

namespace Process
{
//! Whether a cable that is on is connected to the port
SCORE_LIB_PROCESS_EXPORT bool hasCableOn(const Port& port);

//! Whether a cable or an address that is on is connected to the port
SCORE_LIB_PROCESS_EXPORT bool isFed(const Port& port);
}
