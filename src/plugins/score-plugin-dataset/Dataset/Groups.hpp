#pragma once
#include <ossia/network/dataspace/dataspace.hpp>

#include <QString>

#include <Dataset/Table.hpp>

#include <score_plugin_dataset_export.h>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Dataset
{
/**
 * @brief Columns of one number each played as one vector: x, y, z as a
 * position, r, g, b as a colour.
 *
 * The members are found by name, like the selected columns: a file read
 * again with its columns moved keeps its groups. The unit is how ossia
 * writes it ("position.cart3D", "color.rgb"); empty, the group is a plain
 * vector.
 */
struct ColumnGroup
{
  std::string name;
  //! At least 2 column names, in the order of the vector; more than 4 are
  //! played as a list
  std::vector<std::string> members;
  std::string unit;

  bool operator==(const ColumnGroup&) const noexcept = default;
};
using ColumnGroups = std::vector<ColumnGroup>;

//! At most this many groups: their outlets have ids of their own.
inline constexpr int maxColumnGroups = 256;
//! At most this many columns in a group. Up to 4 a vecN, more a list.
inline constexpr int maxGroupMembers = 256;
//! The most a group can have and still be one vector
inline constexpr int maxVectorMembers = 4;

//! A column a group can take: one number, float or integer.
SCORE_PLUGIN_DATASET_EXPORT
bool groupable(const ColumnInfo& c) noexcept;

//! The columns of @p g in @p columns, in its order; empty when one is not
//! there or cannot be in a group.
SCORE_PLUGIN_DATASET_EXPORT
std::vector<int> groupColumns(const ColumnGroup& g, std::span<const ColumnInfo> columns);

//! The unit of @p g when it fits a vector of its size; none otherwise.
SCORE_PLUGIN_DATASET_EXPORT
ossia::unit_t groupUnit(const ColumnGroup& g);

//! The units a vector of @p size floats can have, a plain vector first ("").
//! More than 4: a list, without unit.
SCORE_PLUGIN_DATASET_EXPORT
std::vector<std::string> groupUnits(int size);

//! "Position (x y z)", "Color (r g b)", "vec3", "List of 6": for the menus.
SCORE_PLUGIN_DATASET_EXPORT
QString groupUnitName(std::string_view unit, int size);

//! A name for columns grouped by hand: what their names share ("pos" for
//! pos_x, pos_y), else after the unit ("position", "color", ...).
SCORE_PLUGIN_DATASET_EXPORT
std::string groupName(std::span<const std::string> members, std::string_view unit);

/**
 * @brief The groups that the names of the columns suggest.
 *
 * Among the columns of one number, with a common base: `x y z`, `pos_x
 * pos_y pos_z`, `pos.x`, `posX`; `x y`; `r g b (a)` and `red green blue
 * (alpha)`; `yaw pitch roll`; `w x y z` and `qw qx qy qz` as a quaternion;
 * `lat lon (alt)`. The members must have the same unit text.
 *
 * The dataspace follows when the units allow it: a position in metres or
 * without unit, Euler angles in degrees or without unit, colours whose
 * values are within [0, 1] (rgba up to 255: rgba8). Otherwise, and for
 * latitudes and longitudes, which have no ossia dataspace, a plain vector.
 * A column goes in one group at most.
 */
SCORE_PLUGIN_DATASET_EXPORT
ColumnGroups suggestGroups(std::span<const ColumnInfo> columns);
}
