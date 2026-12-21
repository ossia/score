#include "SaveMediaCredits.hpp"

#include <QFileDialog>
#include <QSaveFile>

namespace Library
{
void saveMediaCredits(
    QWidget* parent, const QString& suggestedFile, const QString& text,
    std::function<void(QString, QString)> finished)
{
  auto* dialog = new QFileDialog{
      parent, QObject::tr("Save media credits"), {}, QObject::tr("Text files (*.txt)")};
  dialog->setOption(QFileDialog::DontUseNativeDialog);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->setAcceptMode(QFileDialog::AcceptSave);
  dialog->setDefaultSuffix(QStringLiteral("txt"));
  dialog->selectFile(suggestedFile);
  QObject::connect(
      dialog, &QFileDialog::fileSelected, parent,
      [text, finished = std::move(finished)](const QString& path) {
    QSaveFile file{path};
    const QByteArray bytes = text.toUtf8() + '\n';
    if(!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()
       || !file.commit())
      finished({}, file.errorString());
    else
      finished(path, {});
  });
  dialog->open();
}
}
