// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "MetadataWidget.hpp"

#include <Scenario/Inspector/ColorButton.hpp>
#include <Scenario/Inspector/CommentEdit.hpp>

#include <score/model/ModelMetadata.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/InspectorSection.hpp>

#include <QLineEdit>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Scenario::MetadataWidget)
W_OBJECT_IMPL(Scenario::CommentEdit)
namespace Scenario
{
MetadataWidget::MetadataWidget(
    const score::ModelMetadata& metadata, const score::CommandStackFacade& m,
    const QObject* docObject, QWidget* parent)
    : QWidget(parent)
    , m_metadata{metadata}
    , m_commandDispatcher{m}
{
  setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
  auto* lay = new Inspector::VBoxLayout{this};
  auto* form = new Inspector::Form;
  lay->addWidget(form);
  auto& rows = form->rows();

  // Name, with the colour of the object
  m_nameLine = new QLineEdit;
  m_nameLine->setObjectName(QStringLiteral("ObjectName"));
  {
    auto f = m_nameLine->font();
    f.setBold(true);
    m_nameLine->setFont(f);
  }
  score::setHelp(
      m_nameLine, tr("Name"),
      tr("Name\nThe name of the object: in the score, and for scripts."));
  m_color = new ColorButton;
  m_color->setObjectName(QStringLiteral("ObjectColor"));
  score::setHelp(m_color, tr("Color"), tr("Color\nThe color of the object in the score."));
  connect(m_color, &ColorButton::colorChosen, this, &MetadataWidget::colorChanged);
  m_nameField = new Inspector::CheckedField{m_nameLine};
  rows.addRow(tr("Name"), m_color, m_nameField);

  m_labelLine = new QLineEdit;
  m_labelLine->setObjectName(QStringLiteral("ObjectLabel"));
  score::setHelp(
      m_labelLine, tr("Label"), tr("Label\nA text shown with the object in the score."));
  rows.addRow(tr("Label"), m_labelLine);

  m_comments = new CommentEdit{metadata.getComment(), nullptr};
  m_comments->setObjectName(QStringLiteral("ObjectComment"));
  m_comments->setTabChangesFocus(true);
  m_comments->setFixedHeight(
      2 * m_comments->fontMetrics().lineSpacing()
      + int(2 * m_comments->document()->documentMargin()) + 2);
  score::setHelp(m_comments, tr("Comment"), tr("Comment\nNotes about the object."));
  rows.addRow(tr("Comment"), m_comments);

  connect(m_nameLine, &QLineEdit::editingFinished, this, [this] {
    const auto text = m_nameLine->text();
    if(text.isEmpty())
    {
      m_nameLine->setText(m_metadata.getName());
      m_nameField->refuse(tr("An object always has a name."));
    }
    else if(text != m_metadata.getName())
    {
      m_nameField->accept();
      scriptingNameChanged(text);
    }
  });
  connect(m_labelLine, &QLineEdit::editingFinished, this, [this] {
    labelChanged(m_labelLine->text());
  });
  connect(m_comments, &CommentEdit::editingFinished, this, [this] {
    commentsChanged(m_comments->toPlainText());
  });

  // Each field on its own: what is being typed in one stays when another changes
  con(metadata, &score::ModelMetadata::NameChanged, this, [this] { showName(); });
  con(metadata, &score::ModelMetadata::LabelChanged, this, [this] { showLabel(); });
  con(metadata, &score::ModelMetadata::CommentChanged, this, [this] { showComment(); });
  con(metadata, &score::ModelMetadata::ColorChanged, this, [this] { showColor(); });
  updateAsked();
}

MetadataWidget::~MetadataWidget() { }

void MetadataWidget::updateAsked()
{
  showName();
  showLabel();
  showComment();
  showColor();
}

// Setting the same text again would move the cursor

void MetadataWidget::showName()
{
  m_nameField->accept();
  if(const auto name = m_metadata.getName(); m_nameLine->text() != name)
    m_nameLine->setText(name);
}

void MetadataWidget::showLabel()
{
  if(const auto label = m_metadata.getLabel(); m_labelLine->text() != label)
    m_labelLine->setText(label);
}

void MetadataWidget::showComment()
{
  if(const auto comment = m_metadata.getComment(); m_comments->toPlainText() != comment)
    m_comments->setPlainText(comment);
}

void MetadataWidget::showColor()
{
  m_color->setColor(m_metadata.getColor().getBrush().color());
}
}
