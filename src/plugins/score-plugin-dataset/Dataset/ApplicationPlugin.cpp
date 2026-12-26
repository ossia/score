#include "ApplicationPlugin.hpp"

#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <QApplication>
#include <QEventLoop>
#include <QPointer>
#include <QProgressDialog>
#include <QTimer>

#include <Dataset/Model.hpp>

#include <memory>
#include <vector>

namespace Dataset
{
namespace
{
//! The processes of the document that embed a table still being read.
std::vector<QPointer<ProcessModel>> embeddedReads(score::Document& doc)
{
  std::vector<QPointer<ProcessModel>> res;
  for(auto* p : doc.findChildren<ProcessModel*>())
    if(p->storage() == StorageMode::Embedded && p->status() == ProcessModel::Status::Loading)
      res.emplace_back(p);
  return res;
}
}

void finishEmbeddedReads(score::Document& doc)
{
  auto pending = embeddedReads(doc);
  if(pending.empty())
    return;

  std::unique_ptr<QProgressDialog> dialog;
  if(qobject_cast<QApplication*>(qApp))
  {
    dialog = std::make_unique<QProgressDialog>(
        QObject::tr("Embedding data..."), QString{}, 0, 1000,
        QApplication::activeWindow());
    dialog->setWindowTitle(QObject::tr("Saving"));
    dialog->setWindowModality(Qt::ApplicationModal);
    dialog->setCancelButton(nullptr);
    dialog->setMinimumDuration(200);
    dialog->setValue(0);
  }

  // The reads end on workers and come back through the event loop: it turns,
  // without user input, until none is left.
  QEventLoop loop;
  QTimer poll;
  poll.setInterval(16);
  QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
    double done = 0.;
    int left = 0;
    for(const auto& p : pending)
    {
      if(!p || p->storage() != StorageMode::Embedded
         || p->status() != ProcessModel::Status::Loading)
      {
        done += 1.;
        continue;
      }
      left++;
      done += std::max(0., p->readProgress());
    }
    if(dialog)
      dialog->setValue(int(1000. * done / double(pending.size())));
    if(left == 0)
      loop.quit();
  });
  poll.start();
  loop.exec(QEventLoop::ExcludeUserInputEvents);
}

ApplicationPlugin::ApplicationPlugin(const score::GUIApplicationContext& ctx)
    : score::GUIApplicationPlugin{ctx}
{
  QObject::connect(
      &ctx.docManager, &score::DocumentManager::documentAboutToBeSaved, this,
      [](score::Document* doc) {
    if(doc)
      finishEmbeddedReads(*doc);
  });
}

ApplicationPlugin::~ApplicationPlugin() = default;
}
