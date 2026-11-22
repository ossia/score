#include "ChangeElementTags.hpp"

#include <score/model/ModelMetadata.hpp>
#include <score/serialization/DataStreamVisitor.hpp>

#include <core/document/DocumentModel.hpp>

#include <QJsonDocument>
#include <QJsonObject>

namespace Scenario::Command
{
static ObjectPath pathFromDocument(const QObject& obj)
{
  const QObject* root = &obj;
  while(root->parent() && !qobject_cast<const score::DocumentModel*>(root))
    root = root->parent();

  auto full = ObjectPath::pathBetweenObjects(root, &obj);
  auto& v = full.vec();
  return ObjectPath{{v.begin() + 1, v.end()}};
}

ChangeElementTags::ChangeElementTags(const QObject& obj, QVariantMap newTags)
    : m_path{pathFromDocument(obj)}
    , m_new{std::move(newTags)}
{
  if(auto md = metadataOf(&obj))
    m_old = md->getTags();
}

score::ModelMetadata* ChangeElementTags::metadataOf(const QObject* obj) noexcept
{
  if(!obj)
    return nullptr;
  return obj->findChild<score::ModelMetadata*>({}, Qt::FindDirectChildrenOnly);
}

void ChangeElementTags::apply(
    const score::DocumentContext& ctx, const QVariantMap& tags) const
{
  if(auto md = metadataOf(m_path.findObject(ctx)))
    md->setTags(tags);
}

void ChangeElementTags::undo(const score::DocumentContext& ctx) const
{
  apply(ctx, m_old);
}

void ChangeElementTags::redo(const score::DocumentContext& ctx) const
{
  apply(ctx, m_new);
}

static QByteArray toBytes(const QVariantMap& m)
{
  return QJsonDocument(QJsonObject::fromVariantMap(m)).toJson(QJsonDocument::Compact);
}

static QVariantMap fromBytes(const QByteArray& b)
{
  return QJsonDocument::fromJson(b).object().toVariantMap();
}

void ChangeElementTags::serializeImpl(DataStreamInput& s) const
{
  s << m_path << toBytes(m_old) << toBytes(m_new);
}

void ChangeElementTags::deserializeImpl(DataStreamOutput& s)
{
  QByteArray o, n;
  s >> m_path >> o >> n;
  m_old = fromBytes(o);
  m_new = fromBytes(n);
}
}
