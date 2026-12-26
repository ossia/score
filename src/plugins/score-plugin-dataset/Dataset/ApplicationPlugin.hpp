#pragma once
#include <score/plugins/application/GUIApplicationPlugin.hpp>

#include <QObject>

#include <score_plugin_dataset_export.h>

namespace score
{
class Document;
}
namespace Dataset
{
//! Before a document is saved, the reads of the tables it embeds and does not
//! hold yet are waited for, with their progress, so that the file saved holds
//! them. The reads run on workers: nothing but the GUI waits.
SCORE_PLUGIN_DATASET_EXPORT
void finishEmbeddedReads(score::Document& doc);

class ApplicationPlugin final
    : public QObject
    , public score::GUIApplicationPlugin
{
public:
  explicit ApplicationPlugin(const score::GUIApplicationContext& ctx);
  ~ApplicationPlugin() override;
};
}
