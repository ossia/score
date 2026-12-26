// Closing a modified document that was never saved: "Save" asks for a file, and
// the document only goes away once it is written there.

#include <score/command/Command.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QMainWindow>
#include <QMessageBox>
#include <QTemporaryDir>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <vector>

namespace
{
const CommandGroupKey& testCommandGroup()
{
  static const CommandGroupKey k{"SaveOnCloseTest"};
  return k;
}

struct MarkDirty final : public score::Command
{
  void undo(const score::DocumentContext&) const override { }
  void redo(const score::DocumentContext&) const override { }
  const CommandGroupKey& parentKey() const noexcept override
  {
    return testCommandGroup();
  }
  const CommandKey& key() const noexcept override
  {
    static const CommandKey k{"MarkDirty"};
    return k;
  }
  QString description() const override { return QStringLiteral("Mark dirty"); }
  void serializeImpl(DataStreamInput&) const override { }
  void deserializeImpl(DataStreamOutput&) override { }
};

//! Answers the questions of a close as they are asked
struct Answers
{
  std::vector<QMessageBox::StandardButton> questions;
  //! Where to save. Empty: the file dialog is cancelled
  QString file;
  std::size_t asked{};
  int files_asked{};
  QTimer timer;

  Answers(std::vector<QMessageBox::StandardButton> q, QString f)
      : questions{std::move(q)}
      , file{std::move(f)}
  {
    timer.setInterval(20);
    QObject::connect(&timer, &QTimer::timeout, [this] { answer(); });
    timer.start();
  }

  void answer()
  {
    auto* const w = QApplication::activeModalWidget();
    if(auto* const box = qobject_cast<QMessageBox*>(w))
    {
      const auto n = asked++;
      box->done(n < questions.size() ? questions[n] : QMessageBox::Cancel);
    }
    else if(auto* const dialog = qobject_cast<QFileDialog*>(w))
    {
      files_asked++;
      if(file.isEmpty())
        return dialog->reject();
      dialog->setDirectory(QFileInfo{file}.absolutePath());
      dialog->setFocus();
      dialog->selectFile(QFileInfo{file}.fileName());
      static_cast<QDialog*>(dialog)->done(QDialog::Accepted);
    }
  }
};

score::Document& modified(const score::GUIApplicationContext& ctx)
{
  auto* const doc = score::test::new_document(ctx);
  REQUIRE(doc);
  doc->commandStack().redoAndPush(new MarkDirty);
  REQUIRE(!doc->commandStack().isAtSavedIndex());
  return *doc;
}

template <typename F>
void withDialogs(F&& f)
{
  // The dialog of the desktop is not a widget that can be answered
  QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    REQUIRE(ctx.applicationSettings.gui);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    f(ctx, dir.filePath("saved.score"));
  });
}
}

TEST_CASE("A close whose save is cancelled keeps the document", "[document][close][gui]")
{
  withDialogs([](const score::GUIApplicationContext& ctx, const QString&) {
    auto& doc = modified(ctx);
    Answers answers{{QMessageBox::Save}, {}};
    CHECK(!ctx.docManager.closeDocument(ctx, doc));
    CHECK(answers.asked == 1);
    CHECK(answers.files_asked == 1);
    REQUIRE(ctx.docManager.documents().size() == 1);
    REQUIRE(ctx.docManager.documents().front() == &doc);
    CHECK(!doc.commandStack().isAtSavedIndex());
  });
}

TEST_CASE("A close whose save succeeds writes the document", "[document][close][gui]")
{
  withDialogs([](const score::GUIApplicationContext& ctx, const QString& file) {
    auto& doc = modified(ctx);
    Answers answers{{QMessageBox::Save}, file};
    CHECK(ctx.docManager.closeDocument(ctx, doc));
    CHECK(answers.files_asked == 1);
    CHECK(ctx.docManager.documents().empty());
    CHECK(QFileInfo{file}.size() > 0);
  });
}

TEST_CASE("A close without saving asks for no file", "[document][close][gui]")
{
  withDialogs([](const score::GUIApplicationContext& ctx, const QString& file) {
    auto& doc = modified(ctx);
    Answers answers{{QMessageBox::Discard}, file};
    CHECK(ctx.docManager.closeDocument(ctx, doc));
    CHECK(answers.asked == 1);
    CHECK(answers.files_asked == 0);
    CHECK(ctx.docManager.documents().empty());
    CHECK(!QFileInfo::exists(file));
  });
}

TEST_CASE("A save cancelled at exit keeps score open", "[document][close][gui]")
{
  withDialogs([](const score::GUIApplicationContext& ctx, const QString& file) {
    auto& first = modified(ctx);
    modified(ctx);
    REQUIRE(ctx.docManager.documents().size() == 2);
    REQUIRE(ctx.mainWindow);
    {
      // The last one is closed first
      Answers answers{{QMessageBox::Discard, QMessageBox::Save}, {}};
      CHECK(!ctx.mainWindow->close());
      CHECK(answers.asked == 2);
      CHECK(answers.files_asked == 1);
    }
    REQUIRE(ctx.docManager.documents().size() == 1);
    REQUIRE(ctx.docManager.documents().front() == &first);
    CHECK(!first.commandStack().isAtSavedIndex());

    Answers answers{{QMessageBox::Save}, file};
    CHECK(ctx.mainWindow->close());
    CHECK(ctx.docManager.documents().empty());
    CHECK(QFileInfo{file}.size() > 0);
  });
}

TEST_CASE("A close after a failed save asks again", "[document][close][gui]")
{
  withDialogs([](const score::GUIApplicationContext& ctx, const QString& score) {
    auto& manager = ctx.docManager;
    for(const QString& file : {score, QString{score + "bin"}})
    {
      CAPTURE(file.toStdString());
      auto& doc = modified(ctx);
      const auto count = manager.documents().size();
      REQUIRE(manager.saveDocumentAs(doc, file));
      REQUIRE(doc.commandStack().isAtSavedIndex());
      doc.commandStack().redoAndPush(new MarkDirty);

      // The file cannot be replaced once it is written: a folder has its name
      const auto hook = QObject::connect(
          &manager, &score::DocumentManager::documentAboutToBeSaved, &doc, [&] {
        CHECK(QFile::remove(file));
        CHECK(QDir{}.mkdir(file));
      });
      CHECK(!manager.saveDocument(doc));
      QObject::disconnect(hook);
      CHECK(!doc.commandStack().isAtSavedIndex());

      {
        Answers answers{{QMessageBox::Cancel}, {}};
        CHECK(!manager.closeDocument(ctx, doc));
        CHECK(answers.asked == 1);
      }
      REQUIRE(manager.documents().size() == count);

      REQUIRE(QDir{}.rmdir(file));
      CHECK(manager.saveDocument(doc));
      CHECK(doc.commandStack().isAtSavedIndex());
      CHECK(QFileInfo{file}.size() > 0);
      CHECK(manager.closeDocument(ctx, doc));
    }
  });
}

TEST_CASE("A copy of a document in memory does not save it", "[document][close][gui]")
{
  withDialogs([](const score::GUIApplicationContext& ctx, const QString&) {
    auto& doc = modified(ctx);
    CHECK(!doc.saveAsByteArray().isEmpty());
    CHECK(!doc.commandStack().isAtSavedIndex());
    JSONReader w;
    doc.saveAsJson(w);
    CHECK(!doc.commandStack().isAtSavedIndex());
    Answers answers{{QMessageBox::Discard}, {}};
    CHECK(ctx.docManager.closeDocument(ctx, doc));
    CHECK(answers.asked == 1);
  });
}
