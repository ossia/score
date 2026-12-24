#pragma once
#include <score/model/IdentifiedObjectAbstract.hpp>
#include <score/selection/SelectionDispatcher.hpp>

#include <QLabel>
#include <QPointer>

#include <score_lib_inspector_export.h>

#include <verdigris>

namespace score
{
class ModelMetadata;
}

namespace Inspector
{
//! The name of another object, which selects it: it follows its renames.
class SCORE_LIB_INSPECTOR_EXPORT ObjectLink final : public QLabel
{
  W_OBJECT(ObjectLink)
public:
  ObjectLink(
      const score::ModelMetadata& metadata, const IdentifiedObjectAbstract& object,
      const score::SelectionDispatcher& dispatcher, const QString& suffix = {},
      QWidget* parent = nullptr);
  ~ObjectLink() override;

private:
  QPointer<const IdentifiedObjectAbstract> m_object;
};
}
