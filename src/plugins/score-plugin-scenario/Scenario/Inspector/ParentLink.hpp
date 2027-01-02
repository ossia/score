#pragma once
#include <Inspector/ObjectLink.hpp>

#include <score/selection/SelectionDispatcher.hpp>
#include <score/widgets/MarginLess.hpp>

#include <QHBoxLayout>
#include <QWidget>

namespace Scenario
{
//! A link to the object that has the one shown, which can become another one
class ParentLink final : public QWidget
{
public:
  ParentLink(const QString& name, const score::SelectionDispatcher& dispatcher)
      : m_name{name}
      , m_dispatcher{dispatcher}
      , m_layout{new score::MarginLess<QHBoxLayout>{this}}
  {
  }

  //! Nothing without an object
  template <typename T>
  void setParentObject(const T* object)
  {
    delete m_link;
    m_link = nullptr;
    if(!object)
      return;
    m_link = new Inspector::ObjectLink{object->metadata(), *object, m_dispatcher};
    m_link->setObjectName(m_name);
    m_layout->addWidget(m_link);
  }

private:
  QString m_name;
  score::SelectionDispatcher m_dispatcher;
  QHBoxLayout* m_layout{};
  Inspector::ObjectLink* m_link{};
};
}
