#pragma once
#include <ossia/network/dataspace/dataspace.hpp>

#include <QString>
#include <QStringList>

#include <Dataset/Table.hpp>

#include <score_plugin_dataset_export.h>

#include <string_view>

namespace Dataset
{
/**
 * @brief The ossia unit a column's unit text names, or none.
 *
 * SI symbols are matched with their case ("m", "ms", "km/h"; "M" and "S" are
 * not metres and seconds), unit words without it ("Meters", "DEGREES"). The
 * UDUNITS spellings of NetCDF/CF files are read too: "m s-1", "m.s-1",
 * "degrees_north", "degrees_east" (an angle in degrees: latitudes and
 * longitudes convert to radians like any angle).
 *
 * The units as score writes them are read too: "speed.km/h".
 *
 * Only units ossia has a dataspace for are mapped: distance, speed, angle,
 * time (s, ms, Hz, bpm) and gain (dB). Temperatures, percentages, pressures,
 * minutes, hours or microseconds have none: their text stays as it is.
 */
SCORE_PLUGIN_DATASET_EXPORT
ossia::unit_t unitFromText(std::string_view text);

//! The unit a column's outlet declares: the mapped unit of a column that
//! emits one number; none for vectors, lists and text.
SCORE_PLUGIN_DATASET_EXPORT
ossia::unit_t columnUnit(const ColumnInfo& c);

//! How a column's unit is shown: the mapped unit as the user writes it
//! ("m/s" for "m s-1"), else the text of the file.
SCORE_PLUGIN_DATASET_EXPORT
QString unitLabel(std::string_view text);

//! The units a column's unit can map to, as they are shown ("km/h"), each
//! once: what a unit field offers. Each maps back to its unit.
SCORE_PLUGIN_DATASET_EXPORT
QStringList unitChoices();

//! "m/s", "deg": the unit without its dataspace, as the user writes it;
//! empty for no unit.
SCORE_PLUGIN_DATASET_EXPORT
QString prettyUnit(const ossia::unit_t& u);
}
