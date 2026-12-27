#pragma once
#include <QMimeData>

#include <score_lib_base_export.h>

#include <memory>

namespace score
{
struct DocumentContext;

//! Copied objects, with the document they come from: a <PROJECT>: path means
//! something else in another one.
SCORE_LIB_BASE_EXPORT
void copyToClipboard(std::unique_ptr<QMimeData> data, const score::DocumentContext& ctx);

//! What was copied, for this document: the files are the same.
class SCORE_LIB_BASE_EXPORT CopiedObjects
{
public:
  explicit CopiedObjects(const score::DocumentContext& ctx);

  //! Never null
  const QMimeData* operator->() const noexcept { return m_data; }
  const QMimeData& operator*() const noexcept { return *m_data; }

private:
  std::unique_ptr<QMimeData> m_moved;
  const QMimeData* m_data{};
};
}
