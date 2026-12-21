#pragma once
#include <Dataset/Reader.hpp>

namespace Dataset
{
/**
 * @brief NumPy .npy arrays: format versions 1 to 3, one or two dimensions in
 * C order, little-endian floats, integers and booleans. A 2D array of shape
 * (rows, columns) gives one column per second index.
 */
class SCORE_PLUGIN_DATASET_EXPORT NPYReader final : public Reader
{
  SCORE_CONCRETE("4a7e5b1e-2f0b-4d7f-8a46-3cfe6f1ab0a2")
public:
  QString format() const noexcept override;
  QSet<QString> extensions() const noexcept override;
  std::optional<Probe> probe(const QString& path, QString& error) const override;
  TablePtr read(
      const QString& path, const Recipe& recipe, Progress& progress,
      QString& error) const override;
  //! rows × columns × 4 bytes, from the header.
  int64_t memoryEstimate(const QString& path, const Recipe& recipe) const override;
  bool canStream() const noexcept override { return true; }
  bool columnsFromMetadata() const noexcept override { return true; }
  //! Rows are at fixed offsets: read where they are.
  StreamPtr openStream(
      const QString& path, const Recipe& recipe, Progress& progress,
      QString& error) const override;

  static TablePtr readData(
      std::string_view data, const Recipe& recipe, Progress& progress,
      QString& error);
};
}
