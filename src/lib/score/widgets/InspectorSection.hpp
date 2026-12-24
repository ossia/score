#pragma once
#include <score/widgets/CollapsibleSection.hpp>
#include <score/widgets/Layout.hpp>

#include <score_lib_base_export.h>

namespace Inspector
{
/**
 * @brief Rows of an inspector, from one side of the panel to the other.
 *
 * The widgets that have details_property set get a band of their own behind
 * them, as wide as the panel.
 */
class SCORE_LIB_BASE_EXPORT Form : public QWidget
{
  W_OBJECT(Form)
public:
  explicit Form(QWidget* parent = nullptr);
  ~Form() override;

  Layout& rows() const noexcept { return *m_rows; }

  //! A line above, as the one above the title of a section
  void setDivider(bool b);

  //! Space above and under the rows, before the scale of the font
  void setPadding(int px);

  //! Name of the property that marks the widgets drawn on a band
  static constexpr const char* details_property = "inspectorDetails";

protected:
  void paintEvent(QPaintEvent* event) override;
  bool event(QEvent* event) override;

private:
  void setMargins();

  Layout* m_rows{};
  int m_padding{};
  bool m_divider{};
};

//! A titled part of an inspector, which folds under its header
class SCORE_LIB_BASE_EXPORT Section : public score::CollapsibleSection
{
  W_OBJECT(Section)
public:
  explicit Section(const QString& title, QWidget* parent = nullptr);
  ~Section() override;

  Layout& rows() const noexcept { return m_form->rows(); }
  Form* form() const noexcept { return m_form; }

  //! After the rows, on the whole width between the margins of the panel
  void addWidget(QWidget* widget);

private:
  Form* m_form{};
};
}
