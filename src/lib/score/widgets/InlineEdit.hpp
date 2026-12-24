#pragma once
#include <QLineEdit>

#include <score_lib_base_export.h>

#include <functional>

#include <verdigris>

namespace score
{
/**
 * @brief The line of text that opens over a field to type its value.
 *
 * It ends once: with Return, with Escape, or when the focus goes elsewhere,
 * whether or not something was typed. It then deletes itself.
 */
class SCORE_LIB_BASE_EXPORT InlineEdit final : public QLineEdit
{
  W_OBJECT(InlineEdit)

public:
  enum class End
  {
    Confirmed,
    Left,
    Cancelled
  };

  //! `onEnd` returns false to stay open, for a text that has to be corrected
  InlineEdit(const QString& text, std::function<bool(End)> onEnd, QWidget* parent);
  ~InlineEdit() override;

  //! Whether the text is another one than at the start
  bool edited() const { return text() != m_initial; }

protected:
  bool event(QEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void focusOutEvent(QFocusEvent* event) override;

private:
  void end(End how);

  QString m_initial;
  std::function<bool(End)> m_onEnd;
  bool m_ended{};
};
}
