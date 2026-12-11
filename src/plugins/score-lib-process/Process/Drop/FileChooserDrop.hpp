#pragma once
#include <Process/Drop/DeferredFileDrop.hpp>

#include <QStringList>

class QLineEdit;
class QWidget;
namespace Process
{
class FileChooserBase;

//! The same port filter is used for local URLs, deferred hover and delivery.
class SCORE_LIB_PROCESS_EXPORT FileChooserDrop
{
public:
  explicit FileChooserDrop(const QString& filters);
  bool accepts(const QMimeData&) const;
  bool drop(const QMimeData&, const QObject& target, const score::DocumentContext&,
            FileDropReady set) const;
private:
  bool acceptsSuffix(const QString&) const;
  QString firstLocalFile(const QMimeData&) const;
  QStringList m_extensions;
};

SCORE_LIB_PROCESS_EXPORT QLineEdit* makeFileChooserEdit(
    const FileChooserBase&, const score::DocumentContext&, QWidget* parent);
}
