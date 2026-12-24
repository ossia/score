#pragma once
#include <QListWidget>
#include <QPointer>

#include <score_lib_base_export.h>

#include <verdigris>

class QSpinBox;
namespace score
{
class SCORE_LIB_BASE_EXPORT AddRemoveList : public QListWidget
{
  W_OBJECT(AddRemoveList)
public:
  AddRemoveList(const QString& root, const QStringList& data, QWidget* parent);

  void on_itemChanged(QListWidgetItem* item);
  void fix(int k);

  void replaceContent(const QStringList& values);
  QStringList content() const noexcept;
  bool sameContent(const QStringList& values);

  void on_remove();
  void setCount(int i);

  //! The field the number of entries is typed in
  void setCountField(QSpinBox& field);
  //! Shows the saved names, completed to `size` entries if there are fewer, and
  //! their number in the count field. This is no edit: nothing is reported.
  void load(const QStringList& names, int size);

  void changed() E_SIGNAL(SCORE_LIB_BASE_EXPORT, changed)

  //! What makes two names the same one, if they do not have to be identical.
  void setSameName(bool (*f)(const QString&, const QString&)) { m_same = f; }

  static void sanitize(AddRemoveList* changed, const AddRemoveList* other);

private:
  void grow(int size);

  QString m_root;
  QPointer<QSpinBox> m_countField;
  bool (*m_same)(const QString&, const QString&)
      = [](const QString& a, const QString& b) { return a == b; };
  int m_editing = 0;
};
}
