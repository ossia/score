#include "AppliedOnSave.hpp"

#include <QWidget>

namespace score
{
AppliedOnSave::~AppliedOnSave() = default;

void AppliedOnSave::applyFrom(QWidget* widget, const Document& saved)
{
  for(; widget; widget = widget->parentWidget())
  {
    if(auto* const edited = dynamic_cast<AppliedOnSave*>(widget))
    {
      edited->applyBeforeSave(saved);
      return;
    }
  }
}
}
