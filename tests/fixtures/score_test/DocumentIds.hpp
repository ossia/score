#pragma once

// The ids of the documents a test process creates, and what they leave
// behind. A document that was never saved keeps its takes under
// <AppData>/recordings/<its id>: each test document gets an id of its own, so
// that its takes, and what saving it copies, are its own.

#include <QDir>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QString>

#include <cstdint>
#include <vector>

namespace score::test
{
inline std::vector<int32_t>& created_document_ids()
{
  static std::vector<int32_t> ids;
  return ids;
}

//! An id no other document of any test process is likely to have
inline int32_t new_document_id()
{
  const auto id = int32_t(QRandomGenerator::global()->bounded(1, INT32_MAX));
  created_document_ids().push_back(id);
  return id;
}

//! Removes the takes folders of the unsaved documents this process created
inline void remove_created_takes()
{
  const QString root
      = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/recordings/";
  for(int32_t id : created_document_ids())
    QDir{root + QString::number(id)}.removeRecursively();
  created_document_ids().clear();
}
}
