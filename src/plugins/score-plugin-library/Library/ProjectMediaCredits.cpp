#include "DiscoverWidget.hpp"

#include <Library/ContentSource.hpp>
#include <Library/LibrarySettings.hpp>
#include <Library/PortableMedia.hpp>
#include <Library/SaveMediaCredits.hpp>
#include <Process/ExternalFiles.hpp>
#include <Process/FileOperation.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <QPointer>
#include <algorithm>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSet>
#include <QVBoxLayout>

#include <thread>

namespace Library
{
namespace
{
using Refs = QHash<QString, Process::ExternalFileRef>;

Refs referenced(const score::DocumentContext& doc, const score::PathRoots& roots)
{
  Refs paths;
  Process::ExternalFileMap map{[&](const Process::ExternalFileRef& ref) -> QString {
    if(ref.usage == Process::FileUsage::Input && !ref.directory && !ref.path.isEmpty()
       && !score::isRemoteUrl(ref.path))
    {
      const auto path = score::locateFilePath(ref.path, roots);
      auto it = paths.find(path);
      if(it == paths.end())
        paths.insert(path, ref);
      else
      {
        it->rewritable |= ref.rewritable;
        for(const auto& rel : ref.companions)
          if(std::find(it->companions.begin(), it->companions.end(), rel) == it->companions.end())
            it->companions.push_back(rel);
      }
    }
    return {};
  }};
  Process::mapDocumentExternalFiles(doc, map);
  return paths;
}

MediaCredit lookup(const ContentSourceList& sources, const QString& root,
                   const QString& path, std::stop_token stop)
{
  for(const auto& source : sources)
  {
    if(stop.stop_requested())
      return {};
    auto record = source.mediaCreditForFile(path, root, stop);
    if(!record.credit.isEmpty())
      return record;
  }
  return {};
}

class CreditsDialog final : public QDialog
{
public:
  CreditsDialog(
      const score::DocumentContext& doc, const ContentSourceList& sources, QString root,
      QWidget* parent)
      : QDialog{parent}
  {
    setWindowTitle(tr("Project media credits"));
    setObjectName(QStringLiteral("projectMediaCredits"));
    setAttribute(Qt::WA_DeleteOnClose);
    auto* layout = new QVBoxLayout{this};
    auto* status = new QLabel{tr("Checking files used by this score…"), this};
    status->setObjectName(QStringLiteral("projectCreditsStatus"));
    status->setWordWrap(true);
    status->setTextFormat(Qt::PlainText);
    auto* text = new QPlainTextEdit{this};
    text->setReadOnly(true);
    text->setObjectName(QStringLiteral("projectCreditsReport"));
    text->setAccessibleName(tr("Media credits"));
    auto* note = new QLabel{
        tr("Credits identify matching files, not permission to use them. Other files, embedded content and edits may need separate credits."), this};
    note->setWordWrap(true);
    note->hide();
    auto* buttons = new QDialogButtonBox{QDialogButtonBox::Close, this};
    auto* save = buttons->addButton(tr("Save credits…"), QDialogButtonBox::ActionRole);
    save->setObjectName(QStringLiteral("saveProjectMediaCredits"));
    save->setEnabled(false);
    auto* collect = buttons->addButton(tr("Copy approved files"), QDialogButtonBox::ActionRole);
    collect->setToolTip(tr("Copy approved media and its credits into the project"));
    collect->setObjectName(QStringLiteral("collectDiscoverMedia"));
    collect->setEnabled(false);
    layout->addWidget(status);
    layout->addWidget(text);
    layout->addWidget(note);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
    const auto roots = score::pathRoots(doc);
    const auto suggested
        = QDir{roots.documentFolder()}.filePath(QStringLiteral("CREDITS.txt"));
    connect(save, &QPushButton::clicked, this, [this, text, status, suggested] {
      saveMediaCredits(
          this, suggested, text->toPlainText(), [status](QString path, QString error) {
        status->setText(error.isEmpty() ? tr("Saved credits to %1").arg(path) : error);
      });
    });

    QPointer<score::Document> document{&doc.document};
    const auto sameRoots = [document, roots] {
      if(!document)
        return false;
      const auto now = score::pathRoots(document->context());
      return now.documentFile == roots.documentFile && now.library == roots.library;
    };
    connect(&doc.document, &QObject::destroyed, this, &QDialog::close);
    connect(collect, &QPushButton::clicked, this, [=, this] {
      if(!sameRoots())
      {
        status->setText(tr("The project changed. Reopen its media credits."));
        return;
      }
      collect->setEnabled(false);
      status->setText(tr("Copying approved media and credits into the project…"));
      auto paths = referenced(document->context(), roots);
      worker = std::jthread{[=, this, paths = std::move(paths)](std::stop_token stop) {
        QHash<QString, QString> copies;
        QStringList errors;
        for(auto it = paths.begin(); it != paths.end(); ++it)
        {
          if(stop.stop_requested())
            return;
          const auto record = approved.constFind(it.key());
          if(record == approved.constEnd() || !it->rewritable)
            continue;
          auto result = PortableMedia::collect(
              roots.documentFolder(), it.key(), it->kind, *record, it->companions, stop);
          if(result.error.isEmpty())
            copies.insert(it.key(), result.path);
          else
            errors.push_back(QFileInfo{it.key()}.fileName() + ": " + result.error);
        }
        if(stop.stop_requested())
          return;
        QMetaObject::invokeMethod(this, [=, this] {
          if(!sameRoots())
          {
            status->setText(tr("Project changed; no file references were rewritten."));
            return;
          }
          qsizetype relinked{};
          Process::runFileOperation(document->context(), [&](const auto& ref, auto&) -> QString {
            if(ref.usage != Process::FileUsage::Input || ref.directory || !ref.rewritable)
              return {};
            const auto src = score::locateFilePath(ref.path, roots);
            const auto found = copies.constFind(src);
            if(found == copies.constEnd())
              return {};
            for(const auto& rel : ref.companions)
              if(!approved.constFind(src)->companions.contains(rel))
                return {};
            ++relinked;
            return score::relativizeFilePath(*found, roots);
          }, false);
          status->setText(tr("Updated %1 reference(s). Save the score and keep its Discover Media folder with it.").arg(relinked)
                          + (errors.isEmpty() ? QString{} : "\n" + errors.join('\n')));
        }, Qt::QueuedConnection);
      }};
    });
    auto paths = referenced(doc, roots);
    worker = std::jthread{[this, root = std::move(root), paths = std::move(paths), roots,
                           &sources, text, status, note, save, collect](std::stop_token stop) {
      QStringList credits;
      QStringList unverified;
      const auto project = roots.documentFolder();
      const auto media = QDir{root}.filePath("medias");
      QHash<QString, MediaCredit> canCopy;
      qsizetype matched{};
      for(auto it = paths.begin(); it != paths.end(); ++it)
      {
        if(stop.stop_requested())
          return;
        auto record = lookup(sources, root, it.key(), stop);
        const bool imported = !record.credit.isEmpty();
        if(!imported)
          record.credit = PortableMedia::readCredit(project, it.key(), stop);
        if(record.credit.isEmpty())
        {
          if(unverified.size() < 8 && (score::isUnderFolder(it.key(), media)
             || (!project.isEmpty() && score::isUnderFolder(it.key(), QDir{project}.filePath("Discover Media")))))
            unverified << QFileInfo{it.key()}.fileName();
          continue;
        }
        ++matched;
        QString entry = record.credit + tr("\nFile unchanged since import.");
        if(imported && !record.projectCopy)
          entry += tr("\nReference only: copying not approved. Get the original from its source using your own access.");
        else if(imported && it->rewritable)
          canCopy.insert(it.key(), std::move(record));
        credits.push_back(std::move(entry));
      }
      credits.sort();
      credits.removeDuplicates();
      if(stop.stop_requested())
        return;
      QMetaObject::invokeMethod(this, [=, this, canCopy = std::move(canCopy),
                                      report = credits.join(QStringLiteral("\n\n")),
                                      total = paths.size()]() mutable {
        approved = std::move(canCopy);
        text->setPlainText(report);
        text->setPlaceholderText(tr("No matching credits for the files in this score."));
        status->setText(tr("Files with credits: %1 of %2. Approved to copy: %3.")
                            .arg(matched).arg(total).arg(approved.size())
                        + (unverified.isEmpty() ? QString{} : tr("\nCould not verify: %1").arg(unverified.join(", ")))
                        + (project.isEmpty() && !approved.isEmpty() ? tr("\nSave the score before copying files.") : QString{}));
        note->show();
        save->setEnabled(!report.isEmpty());
        collect->setEnabled(!approved.isEmpty() && !roots.documentFolder().isEmpty());
      }, Qt::QueuedConnection);
    }};
  }

private:
  QHash<QString, MediaCredit> approved;
  std::jthread worker;
};
}

void DiscoverWidget::showProjectCredits()
{
  if(auto* doc = m_ctx.docManager.currentDocument())
  {
    auto* dialog = new CreditsDialog{
        doc->context(), m_ctx.interfaces<ContentSourceList>(),
        m_ctx.settings<Settings::Model>().getUserLibraryPath(), this};
    dialog->open();
  }
  else
  {
    m_status->setText(tr("Open a score to see credits for the media it uses."));
    m_status->show();
  }
}
}
