#include "ObjectLink.hpp"

#include <score/model/ModelMetadata.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/tools/Bind.hpp>

#include <QTimer>

#include <wobjectimpl.h>

W_OBJECT_IMPL(Inspector::ObjectLink)
namespace Inspector
{
ObjectLink::ObjectLink(
    const score::ModelMetadata& metadata, const IdentifiedObjectAbstract& object,
    const score::SelectionDispatcher& dispatcher, const QString& suffix, QWidget* parent)
    : QLabel{parent}
    , m_suffix{suffix}
    , m_object{&object}
{
  setTextFormat(Qt::RichText);
  setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
  setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  show(metadata.getName());
  con(metadata, &score::ModelMetadata::NameChanged, this,
      [this](const QString& name) { show(name); });

  // Once the click is handled: selecting rebuilds the inspector, this included
  connect(this, &QLabel::linkActivated, this, [this, stack = &dispatcher.stack()] {
    QTimer::singleShot(0, stack, [stack, object = m_object] {
      if(object)
        score::SelectionDispatcher{*stack}.select(*object);
    });
  });
}

ObjectLink::~ObjectLink() = default;

void ObjectLink::setSuffix(const QString& suffix)
{
  m_suffix = suffix;
  show(m_name);
}

void ObjectLink::show(const QString& name)
{
  m_name = name;
  setText(QStringLiteral("<a href=\"object\">%1</a>%2")
              .arg(name.toHtmlEscaped(), m_suffix.toHtmlEscaped()));
  setToolTip(name + m_suffix);
}
}
