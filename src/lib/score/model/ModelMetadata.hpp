#pragma once
#include <score/model/ColorReference.hpp>
#include <score/serialization/VisitorInterface.hpp>
#include <score/tools/Metadata.hpp>

#include <ossia/detail/flat_map.hpp>

#include <QObject>
#include <QString>
#include <QVariantMap>
#include <qnamespace.h>

#include <score_lib_base_export.h>

#include <optional>
#include <verdigris>
namespace score
{
//! Whether two tag values, or two maps of tags, are the same JSON. The ==
//! of QVariant converts: for it true, 1 and "1" are equal.
SCORE_LIB_BASE_EXPORT bool sameTagValue(const QVariant& a, const QVariant& b);

/**
 * @brief The ModelMetadata class
 */
class SCORE_LIB_BASE_EXPORT ModelMetadata : public QObject
{
  SCORE_SERIALIZE_FRIENDS

  W_OBJECT(ModelMetadata)

public:
  ModelMetadata();

  const QString& getName() const noexcept;
  const QString& getComment() const noexcept;
  ColorRef getColor() const noexcept;
  //! The colour as a skin entry name. ColorRef is a pointer into the skin and
  //! means nothing to a script; the name is what can be read and written.
  QString getColorName() const noexcept;
  const QString& getLabel() const noexcept;

  template <typename T>
  void setInstanceName(const T& t) noexcept
  {
    setName(QString("%1.%2").arg(Metadata<PrettyName_k, T>::get()).arg(t.id().val()));
    m_touchedName = false;
  }

  bool touchedName() const noexcept;
  //! The 3 of "LFO.3"
  std::optional<int> instanceNumber() const noexcept;
  void setName(const QString&) noexcept;
  //! The name with what touchedName() said of it.
  void restoreName(const QString& name, bool touched) noexcept;
  void setComment(const QString&) noexcept;
  void setColor(ColorRef) noexcept;
  //! Ignores a name the skin does not know, rather than clearing the colour.
  void setColorName(const QString&) noexcept;
  void setLabel(const QString&) noexcept;

  //! Free key / value annotations. Values are JSON-compatible: null, bool,
  //! number, string, and lists or maps of those.
  const QVariantMap& getTags() const noexcept;
  void setTags(const QVariantMap&) noexcept;

  void NameChanged(const QString& arg) E_SIGNAL(SCORE_LIB_BASE_EXPORT, NameChanged, arg)
  void CommentChanged(const QString& arg)
      E_SIGNAL(SCORE_LIB_BASE_EXPORT, CommentChanged, arg)
  void ColorChanged(score::ColorRef arg)
      E_SIGNAL(SCORE_LIB_BASE_EXPORT, ColorChanged, arg)
  void LabelChanged(const QString& arg)
      E_SIGNAL(SCORE_LIB_BASE_EXPORT, LabelChanged, arg)
  void TagsChanged(const QVariantMap& arg)
      E_SIGNAL(SCORE_LIB_BASE_EXPORT, TagsChanged, arg)
  void metadataChanged() E_SIGNAL(SCORE_LIB_BASE_EXPORT, metadataChanged)

  PROPERTY(QString, name READ getName WRITE setName NOTIFY NameChanged)
  PROPERTY(QString, comment READ getComment WRITE setComment NOTIFY CommentChanged)
  PROPERTY(ColorRef, color READ getColor WRITE setColor NOTIFY ColorChanged)
  PROPERTY(
      QString, colorName READ getColorName WRITE setColorName NOTIFY ColorChanged)
  PROPERTY(QString, label READ getLabel WRITE setLabel NOTIFY LabelChanged)
  PROPERTY(QVariantMap, tags READ getTags NOTIFY TagsChanged)

private:
  void changeName(const QString& name, bool touched) noexcept;

  QString m_scriptingName;
  QString m_comment;
  ColorRef m_color;
  QString m_label;
  QVariantMap m_tags;
  bool m_touchedName{};
};
}

Q_DECLARE_METATYPE(score::ModelMetadata*)
W_REGISTER_ARGTYPE(score::ModelMetadata*)
