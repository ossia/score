#pragma once
#include <Process/TimeValue.hpp>

#include <QColor>
#include <QRectF>

#include <score_lib_process_export.h>

class QPainter;
namespace Process
{
class ProcessModel;

/**
 * A process drawn small and simply, as in an overview of the score: an
 * automation's curve, a sound's waveform, or for any other process a block.
 * In the colour the timeline draws it with, else the colour of its cables.
 *
 * `rect` spans, horizontally, the interval holding the process from its
 * start to `intervalDuration`, and the process's slot vertically. A process
 * that loops is drawn once per loop. Its layer factory chooses the drawing:
 * see LayerFactory::paintSchematic.
 */
SCORE_LIB_PROCESS_EXPORT
void paintSchematic(
    QPainter& p, const ProcessModel& proc, const QRectF& rect,
    const TimeVal& intervalDuration);

/**
 * Where the process's own duration goes when `rect` spans `duration` of it
 * from its start offset, as LayerFactory::paintSchematic is asked to draw.
 * Wider or narrower than `rect`, and starting before it with an offset.
 */
SCORE_LIB_PROCESS_EXPORT
QRectF schematicDataRect(
    const ProcessModel& proc, const QRectF& rect, const TimeVal& duration);

//! The colour of what the process outputs: audio, MIDI, values, video...
SCORE_LIB_PROCESS_EXPORT
QColor outputColor(const ProcessModel& proc);

//! The colour the timeline draws the process with, when it has one of its
//! own, else outputColor: see LayerFactory::schematicColor
SCORE_LIB_PROCESS_EXPORT
QColor schematicColor(const ProcessModel& proc);

//! The drawing for a process with nothing more specific: a quiet block
SCORE_LIB_PROCESS_EXPORT
void paintSchematicBlock(QPainter& p, const ProcessModel& proc, const QRectF& rect);
}
