#pragma once
#include <QIcon>
#include <QWidget>

#include <score_lib_inspector_export.h>

#include <verdigris>

class QHBoxLayout;
class QLabel;
class QToolButton;

namespace Inspector
{
/**
 * @brief The band at the top of an inspector: what is shown, by icon and name,
 * and the buttons that act on it.
 */
class SCORE_LIB_INSPECTOR_EXPORT Header final : public QWidget
{
  W_OBJECT(Header)
public:
  explicit Header(const QString& kind, QWidget* parent = nullptr);
  ~Header() override;

  void setIcon(const QIcon& icon);
  //! What it is: Interval, State, Process
  void setKind(const QString& kind);
  //! Which one, when the kind does not say it: the type of a process
  void setDetail(const QString& detail);
  const QString& detail() const noexcept { return m_detailText; }

  //! The buttons, from left to right
  QHBoxLayout* buttons() const noexcept { return m_buttons; }

  //! The button that publishes the object in the local device
  static QToolButton* makeScriptableButton(QWidget* parent = nullptr);

  QSize minimumSizeHint() const override;

protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  bool event(QEvent* event) override;

private:
  void layoutButtons();

  QLabel* m_icon{};
  QLabel* m_kind{};
  QLabel* m_detail{};
  QHBoxLayout* m_buttons{};
  QIcon m_pixmaps;
  QString m_detailText;
};
}
