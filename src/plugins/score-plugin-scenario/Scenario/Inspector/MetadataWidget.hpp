#pragma once

#include <Scenario/Commands/Metadata/ChangeElementColor.hpp>
#include <Scenario/Commands/Metadata/ChangeElementComments.hpp>
#include <Scenario/Commands/Metadata/ChangeElementLabel.hpp>
#include <Scenario/Commands/Metadata/ChangeElementName.hpp>
#include <Scenario/Inspector/CommentEdit.hpp>

#include <Inspector/InspectorLayout.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/model/IdentifiedObject.hpp>

#include <QLineEdit>
#include <QPointer>
#include <QString>
#include <QToolButton>
#include <QWidget>

#include <score_plugin_scenario_export.h>
#include <verdigris>

namespace score
{
class ModelMetadata;
}

namespace Scenario
{
class ColorButton;
class CommentEdit;

// TODO move me in Process
class SCORE_PLUGIN_SCENARIO_EXPORT MetadataWidget final : public QWidget
{
  W_OBJECT(MetadataWidget)

public:
  explicit MetadataWidget(
      const score::ModelMetadata& metadata, const score::CommandStackFacade& m,
      const QObject* docObject, QWidget* parent = nullptr);

  ~MetadataWidget();

  template <typename T>
  void setupConnections(const T& model)
  {
    using namespace Scenario::Command;
    using namespace score::IDocument;
    connect(this, &MetadataWidget::scriptingNameChanged, [&](const QString& name) {
      if(!name.isEmpty() && name != model.metadata().getName())
        m_commandDispatcher.submit(new ChangeElementName<T>{model, name});
    });

    connect(this, &MetadataWidget::labelChanged, [&](const QString& newLabel) {
      if(newLabel != model.metadata().getLabel())
        m_commandDispatcher.submit(new ChangeElementLabel<T>{model, newLabel});
    });

    connect(this, &MetadataWidget::commentsChanged, &model, [&](const QString& newComments) {
      if(newComments != model.metadata().getComment())
        m_commandDispatcher.submit(new ChangeElementComments<T>{model, newComments});
    });

    connect(this, &MetadataWidget::colorChanged, [&](score::ColorRef newColor) {
      if(newColor != model.metadata().getColor())
        m_commandDispatcher.submit(new ChangeElementColor<T>{model, newColor});
    });

    /*
    connect(
        this, &MetadataWidget::extendedMetadataChanged,
        [&](const QVariantMap& newM) {
          if (newM != model.metadata().getExtendedMetadata())
            m_commandDispatcher.submit(
                new SetExtendedMetadata<T>{model, newM});
        });
    */
  }

  void updateAsked();

public:
  void scriptingNameChanged(QString arg) E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, scriptingNameChanged, arg);
  void labelChanged(QString arg) E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, labelChanged, arg);
  void commentsChanged(QString arg) E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, commentsChanged, arg);
  void colorChanged(score::ColorRef arg) E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, colorChanged, arg);
  void extendedMetadataChanged(const QVariantMap& arg)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, extendedMetadataChanged, arg);

private:
  void showName();
  void showLabel();
  void showComment();
  void showColor();

  // The panel can outlive its object until the selection is updated
  QPointer<const score::ModelMetadata> m_metadata;
  CommandDispatcher<> m_commandDispatcher;

  QLineEdit* m_nameLine{};
  QLineEdit* m_labelLine{};
  CommentEdit* m_comments{};
  ColorButton* m_color{};
  Inspector::CheckedField* m_nameField{};
};
}
