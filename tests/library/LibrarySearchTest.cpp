// Searching the files of a library: what is listed stays in its folder.

#include <Library/FileSystemModel.hpp>
#include <Library/ItemModelFilterLineEdit.hpp>
#include <Library/RecursiveFilterProxy.hpp>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QTreeView>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>

namespace
{
//! The folders are read in another thread
template <typename F>
bool waitFor(F&& done)
{
  QElapsedTimer t;
  t.start();
  while(!done() && t.elapsed() < 5000)
    QApplication::processEvents(QEventLoop::AllEvents, 10);
  return done();
}

void write(const QString& path)
{
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  f.write("{}");
}
}

TEST_CASE("A search in the library stays in its folder", "[library][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString library = QDir{dir.path()}.canonicalPath() + "/library";
    REQUIRE(QDir{}.mkpath(library + "/effects/tapes"));
    REQUIRE(QDir{}.mkpath(library + "/../elsewhere"));
    write(library + "/effects/tapes/vhs.json");
    write(library + "/effects/blur.json");
    write(library + "/../elsewhere/vhs too.json");

    // As the panels of the user library and of the project do
    Library::FileSystemModel model{ctx, nullptr};
    Library::FileSystemRecursiveFilterProxy proxy;
    proxy.setRecursiveFilteringEnabled(true);
    proxy.setSourceModel(&model);
    QTreeView view;
    view.setModel(&proxy);
    Library::ItemModelFilterLineEdit search{proxy, view, nullptr};
    const auto root = model.setRootPath(library);
    proxy.setRoot(root);
    view.setRootIndex(proxy.mapFromSource(root));
    view.show();

    auto shown = [&] { return model.filePath(proxy.mapToSource(view.rootIndex())); };
    auto rows = [&](const QModelIndex& parent) {
      QStringList out;
      for(int i = 0; i < proxy.rowCount(parent); i++)
        out.push_back(proxy.index(i, 0, parent).data().toString());
      return out;
    };
    REQUIRE(shown() == library);
    REQUIRE(waitFor([&] { return rows(view.rootIndex()) == QStringList{"effects"}; }));

    // Before the folder of the match has been read: nothing matches yet
    for(const QString text : {"v", "vh", "vhs"})
    {
      search.setText(text);
      CHECK(shown() == library);
    }
    CHECK(rows(view.rootIndex()).isEmpty());

    // Read, as when it is opened in the panel, it comes with its folders, and
    // only those of the library
    const auto effects = model.index(library + "/effects");
    model.fetchMore(effects);
    model.fetchMore(model.index(library + "/effects/tapes"));
    CHECK(waitFor([&] { return rows(view.rootIndex()) == QStringList{"effects"}; }));
    CHECK(shown() == library);
    CHECK(rows(proxy.index(0, 0, view.rootIndex())) == QStringList{"tapes"});

    // The first match is selected, in the library too
    search.setText("vhs.");
    CHECK(shown() == library);
    CHECK(view.currentIndex().data().toString() == "vhs.json");

    search.setText("no such file");
    CHECK(shown() == library);
    CHECK(rows(view.rootIndex()).isEmpty());

    search.clear();
    CHECK(shown() == library);
    CHECK(rows(view.rootIndex()) == QStringList{"effects"});
    CHECK(rows(proxy.index(0, 0, view.rootIndex())).size() == 2);
  });
}

TEST_CASE("A search without a folder to show", "[library][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString project = QDir{dir.path()}.canonicalPath();
    REQUIRE(QDir{}.mkpath(project + "/never opened"));
    write(project + "/never opened/a.json");

    Library::FileSystemModel model{ctx, nullptr};
    Library::FileSystemRecursiveFilterProxy proxy;
    proxy.setRecursiveFilteringEnabled(true);
    proxy.setSourceModel(&model);
    QTreeView view;
    view.setModel(&proxy);
    Library::ItemModelFilterLineEdit search{proxy, view, nullptr};
    const auto root = model.setRootPath(project);
    proxy.setRoot(root);
    view.setRootIndex(proxy.mapFromSource(root));
    REQUIRE(waitFor([&] { return proxy.rowCount(view.rootIndex()) == 1; }));

    // From a saved document to a new one: the panel is empty. The folder says
    // that it has something, and has not given it: nothing to look for in it.
    REQUIRE(proxy.hasChildren(proxy.index(0, 0, view.rootIndex())));
    REQUIRE(proxy.rowCount(proxy.index(0, 0, view.rootIndex())) == 0);
    view.setModel(nullptr);
    search.setText("never");
    CHECK(!view.currentIndex().isValid());
  });
}
