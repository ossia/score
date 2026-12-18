#pragma once
#include <Dataset/Reader.hpp>

namespace Dataset
{
/**
 * @brief JSON tables: an array of objects (one per row), an object of arrays
 * (one per column), an array of arrays (rows; the first one may be the names)
 * or an array of values (one column).
 *
 * Numbers and booleans go to the numeric tier, arrays of numbers to the
 * numeric tier when they all have the same length and to the ragged tier
 * otherwise; strings, objects and mixed arrays become generic values.
 */
class SCORE_PLUGIN_DATASET_EXPORT JSONDataReader final : public Reader
{
  SCORE_CONCRETE("6f0f6a3c-5a0e-4c64-9b8a-0f6f7e0d7c11")
public:
  QString format() const noexcept override;
  QSet<QString> extensions() const noexcept override;
  std::optional<Probe> probe(const QString& path, QString& error) const override;
  //! With the header of @p hint: the first array of an array of arrays read
  //! as the names or as a row.
  std::optional<Probe>
  reprobe(const QString& path, const Recipe& hint, QString& error) const override;
  //! The header, for arrays of arrays
  ParseSettings parseSettings() const noexcept override { return {.header = true}; }
  TablePtr read(
      const QString& path, const Recipe& recipe, Progress& progress,
      QString& error) const override;

  static std::optional<Probe>
  probeData(std::string_view data, QString& error, const Recipe* hint = nullptr);
  static TablePtr readData(
      std::string_view data, const Recipe& recipe, Progress& progress,
      QString& error);
};
}
