#pragma once
#include <Scenario/Document/State/ItemModel/ValueItemDelegate.hpp>

namespace Scenario
{
/**
 * @brief Addresses and their values, to be read at a glance.
 *
 * The end of an address and its value are strong, what is before is quiet. Without
 * enough room the parents give way first, from the furthest one.
 */
class SCORE_PLUGIN_SCENARIO_EXPORT MessageItemDelegate final : public ValueItemDelegate
{
public:
  using ValueItemDelegate::ValueItemDelegate;
  ~MessageItemDelegate() override;

  void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index)
      const override;
  QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index)
      const override;
};

//! What is left of "stage/front/" in some width: "…/front/", then "…/"
SCORE_PLUGIN_SCENARIO_TEST_EXPORT QString
shortenedParents(const QString& parents, const QFontMetrics& metrics, int width);
}
