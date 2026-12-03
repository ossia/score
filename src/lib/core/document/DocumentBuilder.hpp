#pragma once
#include <score/document/DocumentRole.hpp>
#include <score/model/Identifier.hpp>
#include <score/serialization/VisitorInterface.hpp>

#include <score_lib_base_export.h>

class QWidget;
namespace score
{
class Document;
class DocumentBackupManager;
class DocumentDelegateFactory;
class DocumentModel;
struct GUIApplicationContext;
struct RestorableDocument;

/**
 * @brief Methods to set-up documents.
 *
 * Facility to construct a Document according to different cases :
 * - Creating a blank, new document.
 * - Loading a document.
 * - Restoring a document after a crash.
 *
 */
class SCORE_LIB_BASE_EXPORT DocumentBuilder
{
public:
  explicit DocumentBuilder(QObject* parentPresenter, QWidget* parentView);

  Document* newDocument(
      const score::GUIApplicationContext& ctx, const Id<DocumentModel>& id,
      score::DocumentDelegateFactory& doctype);

  /**
   * @brief Creates a new, untitled document from an existing .score file.
   *
   * The file is loaded like any document, then detached from its path so that
   * saving never overwrites the template. Returns nullptr on failure.
   */
  Document* newDocumentFromTemplate(
      const score::GUIApplicationContext& ctx, const Id<DocumentModel>& id,
      const QString& templatePath, score::DocumentDelegateFactory& doctype);
  Document* loadDocument(
      const score::GUIApplicationContext& ctx, QString filename,
      score::DocumentDelegateFactory& doctype);
  Document* loadDocument(
      const score::GUIApplicationContext& ctx, QString filename, QByteArray data,
      SerializationIdentifier format, score::DocumentDelegateFactory& doctype,
      DocumentRole role = DocumentRole::Local);
  Document* restoreDocument(
      const score::GUIApplicationContext& ctx, const score::RestorableDocument& doc,
      score::DocumentDelegateFactory& doctype);

private:
  void setBackupManager(Document* doc);

  QObject* m_parentPresenter{};
  QWidget* m_parentView{};
};
}
