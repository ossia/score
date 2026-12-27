#pragma once
#include <score_lib_base_export.h>

#include <functional>
#include <vector>

class QFormLayout;
class QWidget;

namespace Inspector
{
/**
 * @brief The rows of a list of objects at the end of a form, some for each of them.
 *
 * When the list changes, the rows of the objects that are still there are kept:
 * the fewest of them are moved, with what they show, their focus and whether they
 * are hidden. Making rows again takes a hundred times longer.
 */
class SCORE_LIB_BASE_EXPORT FormRows
{
public:
  //! The rows start after those that the form has now. `before`: what Tab leaves to
  //! enter the first one, if the form has nothing else.
  FormRows(QFormLayout& form, QWidget& before);

  /**
   * @param from for each object, in the new order, the place where it was; -1 for
   * those which come. The rows of the others are deleted, before anything else.
   * @param make adds the rows of the object at this place at the end of the form.
   */
  void arrange(const std::vector<int>& from, const std::function<void(int)>& make);

private:
  QFormLayout& m_form;
  QWidget& m_before;
  int m_first{};
  //! How many rows each object has
  std::vector<int> m_counts;
};
}
