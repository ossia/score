#pragma once
#include <QString>
#include <QToolButton>
#include <QWidget>

#include <score_lib_base_export.h>

#include <verdigris>

class QLayout;
namespace score
{
/**
 * @brief The header of a CollapsibleSection: a flat full-width button with a
 * triangle and a title, painted from the palette.
 */
class SCORE_LIB_BASE_EXPORT FlatHeaderButton : public QToolButton
{
  W_OBJECT(FlatHeaderButton)

public:
  using QToolButton::QToolButton;

  enum class Look
  {
    //! A triangle before the title
    Triangle,
    //! A line above, the title in bold, a thin chevron at the end
    Chevron
  };
  void setLook(Look look);

  //! Left edge of the triangle
  static constexpr int arrowX = 8;

protected:
  void paintEvent(QPaintEvent*) override;

private:
  void paintChevron();

  Look m_look{Look::Triangle};
};

/**
 * @brief A titled section whose content folds under its header.
 *
 * It starts expanded. The content is a widget whose layout is given through
 * setContentLayout.
 */
class SCORE_LIB_BASE_EXPORT CollapsibleSection : public QWidget
{
  W_OBJECT(CollapsibleSection)

public:
  explicit CollapsibleSection(const QString& title, QWidget* parent = nullptr);
  ~CollapsibleSection() override;

  enum class Margins
  {
    //! 10 px on the sides, 8 px above and below: a section of a panel of its own
    Panel,
    //! A section among the rows of a form, as in the inspector: the content
    //! starts under the triangle of the header and ends where the other rows
    //! end, so that labels and fields line up with theirs.
    Column
  };

  //! Sets the layout of the content. A section has only one content layout.
  void setContentLayout(QLayout* layout, Margins margins = Margins::Panel);

  //! Shown at the end of the header, before the chevron
  void addHeaderWidget(QWidget* widget);

  FlatHeaderButton* header() const noexcept { return m_header; }
  QWidget* content() const noexcept { return m_contentWidget; }

  void setExpanded(bool expanded);
  bool isExpanded() const;

  void expandedChanged(bool expanded)
      E_SIGNAL(SCORE_LIB_BASE_EXPORT, expandedChanged, expanded)

private:
  FlatHeaderButton* m_header{};
  QWidget* m_contentWidget{};
};
}
