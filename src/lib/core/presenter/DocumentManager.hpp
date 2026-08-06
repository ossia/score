#pragma once
#include <score/plugins/qt_interfaces/PluginRequirements_QtInterface.hpp>
#include <score/tools/Version.hpp>

#include <core/document/DocumentBuilder.hpp>

#include <ossia/detail/json_fwd.hpp>

#include <QObject>
#include <QString>

#include <score_lib_base_export.h>

#include <functional>
#include <vector>
#include <verdigris>
class QRecentFilesMenu;
namespace score
{
class Document;
struct ApplicationContext;
class View;
struct RestorableDocument;
} // namespace score

namespace score
{

struct DocumentList
{
public:
  const std::vector<Document*>& documents() const { return m_documents; }

  std::vector<Document*>& documents() { return m_documents; }

  Document* currentDocument() const { return m_currentDocument; }

  void setCurrentDocument(Document* d) { m_currentDocument = d; }

protected:
  std::vector<Document*> m_documents;
  Document* m_currentDocument{};
};

/**
 * @brief Owns the documents
 */
class SCORE_LIB_BASE_EXPORT DocumentManager
    : public QObject
    , public DocumentList
{
  W_OBJECT(DocumentManager)
public:
  DocumentManager(score::View* view, QObject* parentPresenter);

  void init(const score::GUIApplicationContext& ctx);

  ~DocumentManager();

  auto recentFiles() const { return m_recentFiles; }

  // Document management
  Document* setupDocument(const score::GUIApplicationContext& ctx, score::Document* doc);

  template <typename... Args>
  Document* newDocument(const score::GUIApplicationContext& ctx, Args&&... args)
  {
    prepareNewDocument(ctx);
    return setupDocument(ctx, m_builder.newDocument(ctx, std::forward<Args>(args)...));
  }

  //! New untitled document initialized from a template or example .score file.
  Document* newDocumentFromTemplate(
      const score::GUIApplicationContext& ctx, const QString& templatePath);

  template <typename... Args>
  Document* loadDocument(const score::GUIApplicationContext& ctx, Args&&... args)
  {
    closeVirginDocument(ctx);
    prepareNewDocument(ctx);
    return setupDocument(ctx, m_builder.loadDocument(ctx, std::forward<Args>(args)...));
  }

  template <typename... Args>
  void restoreDocument(const score::GUIApplicationContext& ctx, Args&&... args)
  {
    prepareNewDocument(ctx);
    setupDocument(ctx, m_builder.restoreDocument(ctx, std::forward<Args>(args)...));
  }

  // Restore documents after a crash
  void restoreDocuments(const score::GUIApplicationContext& ctx);

  void setCurrentDocument(const score::GUIApplicationContext& ctx, Document* doc);

  // Returns true if the document was closed.
  bool closeDocument(const score::GUIApplicationContext& ctx, Document&);
  void forceCloseDocument(const score::GUIApplicationContext& ctx, Document&);

  // Methods to save and load
  bool saveDocument(Document&);
  bool saveDocumentAs(Document&);
  bool saveDocumentAs(Document&, const QString& path);

  bool saveStack();
  Document* loadStack(const score::GUIApplicationContext& ctx);
  Document* loadStack(const score::GUIApplicationContext& ctx, const QString&);

  //! Asks the user for a file and opens it.
  //!
  //! \p onDone receives the document, or nullptr if the user cancelled or the
  //! file could not be read. The web file dialog answers through a callback, so
  //! there is nothing to return by the time this call ends.
  Document* loadFile(
      const score::GUIApplicationContext& ctx,
      std::function<void(Document*)> onDone = {});
  Document* loadFile(const score::GUIApplicationContext& ctx, const QString& filename);

  /**
   * @brief Open a project archive: a zip holding a .score and its media.
   *
   * Asks where the project folder should be created, extracts the archive
   * there and opens the extracted score.
   */
  Document* openArchive(const score::GUIApplicationContext& ctx, const QString& archive);

  bool closeAllDocuments(const score::GUIApplicationContext& ctx);

  //! Tears down the documents still open without prompting; given `ctx`, GUI
  //! application plug-ins get on_closeDocument() as in forceCloseDocument().
  //! Must run while the application plug-ins still exist (see ~Presenter).
  void closeRemainingDocuments(const score::GUIApplicationContext* ctx = nullptr);

  bool preparingNewDocument() const;

  struct Loadability
  {
    //! Whether the document can be opened at all.
    bool loadable{};

    //! Plug-ins the document names that this build does not have. It still
    //! opens: what those plug-ins contributed -- processes, their ports,
    //! devices -- is kept verbatim and written back unchanged, so the document
    //! survives a round-trip through this machine.
    std::vector<UuidKey<score::Plugin>> missingPlugins;
  };

  /**
   * @brief checkAndUpdateJson
   * @return whether the document is loadable, and what it names that we lack
   */
  static Loadability
  checkAndUpdateJson(rapidjson::Value&, const score::GUIApplicationContext& ctx);

public:
  void documentChanged(score::Document* arg_1)
      E_SIGNAL(SCORE_LIB_BASE_EXPORT, documentChanged, arg_1)

private:
  void closeVirginDocument(const score::GUIApplicationContext& ctx);
  void prepareNewDocument(const score::GUIApplicationContext& ctx);

  static bool updateJson(
      rapidjson::Value& object, score::Version json_ver, score::Version score_ver);

  void saveRecentFilesState();

  score::View* m_view{};

  DocumentBuilder m_builder;

  QPointer<QRecentFilesMenu> m_recentFiles{};

  bool m_preparingNewDocument{};
};

SCORE_LIB_BASE_EXPORT
Id<score::DocumentModel> getStrongId(const std::vector<score::Document*>& v);

}
