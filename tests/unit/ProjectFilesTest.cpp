// Unit tests for the primitives project consolidation is built on:
// path math against explicit roots, cross-platform file-name sanitizing,
// content comparison, and destination placement (dedup, collisions, reuse).
//
// No application context: everything here takes its roots as arguments, which
// is exactly why score::locateFilePath / relativizeFilePath were split into a
// DocumentContext-free layer.

#include <score/tools/ProjectFiles.hpp>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

using namespace score;

namespace
{
void write_file(const QString& path, const QByteArray& content)
{
  QDir{}.mkpath(QFileInfo{path}.absolutePath());
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  f.write(content);
}

//! Canonical path of a temporary directory: QTemporaryDir hands out a path
//! under /tmp, which is a symlink on some distributions.
QString canonical(const QTemporaryDir& d)
{
  return QFileInfo{d.path()}.canonicalFilePath();
}
}

TEST_CASE("File kinds are guessed from the extension", "[unit][projectfiles]")
{
  CHECK(guessFileKind("/a/b/kick.wav") == FileKind::Audio);
  CHECK(guessFileKind("kick.WAV") == FileKind::Audio);
  CHECK(guessFileKind("clip.MP4") == FileKind::Video);
  CHECK(guessFileKind("logo.png") == FileKind::Image);
  CHECK(guessFileKind("song.mid") == FileKind::Midi);
  CHECK(guessFileKind("head.obj") == FileKind::Model3D);
  CHECK(guessFileKind("blur.frag") == FileKind::Shader);
  CHECK(guessFileKind("patch.pd") == FileKind::Script);
  CHECK(guessFileKind("points.json") == FileKind::Data);

  CHECK(guessFileKind("mystery.qwerty") == FileKind::Unknown);
  CHECK(guessFileKind("noextension") == FileKind::Unknown);

  // Every kind lands in a folder, including the ones we cannot identify.
  CHECK(mediaSubfolder(FileKind::Audio) == "Audio");
  CHECK(mediaSubfolder(FileKind::Video) == "Video");
  CHECK(mediaSubfolder(FileKind::Image) == "Images");
  CHECK_FALSE(mediaSubfolder(FileKind::Unknown).isEmpty());
}

TEST_CASE("What is copied to another project names the same files", "[unit][projectfiles]")
{
  QTemporaryDir dir;
  const auto root = canonical(dir);
  for(auto f : {"/a/samples/drums.wav", "/b/samples/drums.wav", "/b/from/a.wav"})
    write_file(root + f, f);
  const PathRoots a{.documentFile = root + "/a/piece.score", .library = {}};
  const PathRoots b{.documentFile = root + "/b/piece.score", .library = {}};
  const PathRoots unsaved{.documentFile = "Untitled.1", .library = {}};
  const QByteArray copied
      = R"({"File":["<PROJECT>:samples/drums.wav",1.5],"Name":"<PROJECT> drums"})";

  CHECK(moveProjectPaths(copied, a, a) == copied);
  CHECK(moveProjectPaths(copied, unsaved, b) == copied);
  CHECK(moveProjectPaths("<PROJECT>:not json", a, b) == "<PROJECT>:not json");
  const auto absolute = QByteArray{copied}.replace(
      "<PROJECT>:samples", (root + "/a/samples").toUtf8());
  CHECK(moveProjectPaths(copied, a, b) == absolute);
  CHECK(moveProjectPaths(copied, a, unsaved) == absolute);

  // From a project to the one that holds it
  const PathRoots outer{.documentFile = root + "/all.score", .library = {}};
  CHECK(
      moveProjectPaths(copied, a, outer)
      == QByteArray{copied}.replace("<PROJECT>:samples", "<PROJECT>:a/samples"));
}

TEST_CASE("File names are made safe on every platform", "[unit][projectfiles]")
{
  // Any directory part is dropped, whichever separator was used: a document
  // authored on Windows carries backslashes on a Unix machine.
  CHECK(sanitizeFileName("/home/me/kick.wav") == "kick.wav");
  CHECK(sanitizeFileName("C:\\media\\kick.wav") == "kick.wav");

  // Characters Windows rejects.
  CHECK(sanitizeFileName("a<b>c:d\"e|f?g*h.wav") == "a_b_c_d_e_f_g_h.wav");

  // Trailing dots and spaces are not creatable on Windows.
  CHECK(sanitizeFileName("track. ") == "track");
  CHECK(sanitizeFileName("  track.wav") == "track.wav");

  // Reserved DOS device names, with or without an extension.
  CHECK(sanitizeFileName("CON") == "_CON");
  CHECK(sanitizeFileName("nul.wav") == "_nul.wav");
  CHECK(sanitizeFileName("console.wav") == "console.wav");

  // Nothing left to work with.
  CHECK(sanitizeFileName("") == "file");
  CHECK(sanitizeFileName("...") == "file");

  // Very long names are shortened but keep their extension, so the decoders
  // that dispatch on the suffix still work.
  const QString long_name = QString{300, QChar('a')} + ".wav";
  const QString shortened = sanitizeFileName(long_name);
  CHECK(shortened.size() < 130);
  CHECK(shortened.endsWith(".wav"));
}

TEST_CASE("Stored paths resolve against explicit roots", "[unit][projectfiles]")
{
  QTemporaryDir project, library;
  REQUIRE(project.isValid());
  REQUIRE(library.isValid());

  const QString proj = canonical(project);
  const QString lib = canonical(library);

  write_file(proj + "/doc.score", "{}");
  write_file(proj + "/Audio/kick.wav", "kick");
  write_file(lib + "/Samples/snare.wav", "snare");

  const PathRoots roots{.documentFile = proj + "/doc.score", .library = lib};
  CHECK(roots.documentFolder() == proj);

  CHECK(locateFilePath("<PROJECT>:Audio/kick.wav", roots) == proj + "/Audio/kick.wav");
  CHECK(
      locateFilePath("<LIBRARY>:Samples/snare.wav", roots)
      == lib + "/Samples/snare.wav");
  CHECK(locateFilePath("Audio/kick.wav", roots) == proj + "/Audio/kick.wav");
  CHECK(locateFilePath("/elsewhere/x.wav", roots) == "/elsewhere/x.wav");
  CHECK(locateFilePath("", roots).isEmpty());
}

TEST_CASE("Absolute paths become project- or library-relative", "[unit][projectfiles]")
{
  QTemporaryDir project, library, outside;
  REQUIRE(project.isValid());
  REQUIRE(library.isValid());
  REQUIRE(outside.isValid());

  const QString proj = canonical(project);
  const QString lib = canonical(library);
  const QString out = canonical(outside);

  write_file(proj + "/doc.score", "{}");
  write_file(proj + "/Audio/kick.wav", "kick");
  write_file(lib + "/Samples/snare.wav", "snare");
  write_file(out + "/hat.wav", "hat");

  const PathRoots roots{.documentFile = proj + "/doc.score", .library = lib};

  CHECK(
      relativizeFilePath(proj + "/Audio/kick.wav", roots) == "<PROJECT>:Audio/kick.wav");
  CHECK(
      relativizeFilePath(lib + "/Samples/snare.wav", roots)
      == "<LIBRARY>:Samples/snare.wav");

  // Outside both roots: left alone, as chosen, symlinks included.
  CHECK(relativizeFilePath(out + "/hat.wav", roots) == out + "/hat.wav");
#if !defined(_WIN32)
  REQUIRE(QFile::link(out, out + "-link"));
  CHECK(relativizeFilePath(out + "-link/hat.wav", roots) == out + "-link/hat.wav");
#endif

  // Already relative or already prefixed: idempotent.
  CHECK(relativizeFilePath("<PROJECT>:Audio/kick.wav", roots) == "<PROJECT>:Audio/kick.wav");
  CHECK(relativizeFilePath("<LIBRARY>:x.wav", roots) == "<LIBRARY>:x.wav");
  CHECK(relativizeFilePath("Audio/kick.wav", roots) == "Audio/kick.wav");
  CHECK(relativizeFilePath("", roots).isEmpty());
}

TEST_CASE("The project folder of an unwritten document", "[unit][projectfiles]")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const QString root = canonical(tmp);

  // QFileInfo::canonicalPath() answers "." — not an empty string — for a file
  // that does not exist. Taking it at face value anchors the whole project to
  // the current working directory.
  const PathRoots pending{.documentFile = root + "/not-saved-yet.score"};
  CHECK(pending.documentFolder() == root);

  write_file(root + "/kick.wav", "kick");
  CHECK(relativizeFilePath(root + "/kick.wav", pending) == "<PROJECT>:kick.wav");
  CHECK(locateFilePath("<PROJECT>:kick.wav", pending) == root + "/kick.wav");

  // A folder that does not exist either: lexical, but still not "."
  const PathRoots future{.documentFile = root + "/new/deeper/doc.score"};
  CHECK(future.documentFolder() == root + "/new/deeper");

  // No document at all: nothing is project-relative.
  const PathRoots none{};
  CHECK(none.documentFolder().isEmpty());
  CHECK(relativizeFilePath(root + "/kick.wav", none) == root + "/kick.wav");

  // A document that was never saved has a name and no folder: not the working
  // directory, below which every file would otherwise become project-relative.
  const QString cwd = QDir::currentPath();
  QDir::setCurrent(root);
  const PathRoots untitled{.documentFile = "Untitled.abcd"};
  CHECK(untitled.documentFolder().isEmpty());
  CHECK(relativizeFilePath(root + "/kick.wav", untitled) == root + "/kick.wav");
  QDir::setCurrent(cwd);
}

TEST_CASE(
    "A sibling folder sharing a prefix is not mistaken for the project",
    "[unit][projectfiles]")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const QString root = canonical(tmp);

  write_file(root + "/projA/doc.score", "{}");
  write_file(root + "/projAB/kick.wav", "kick");

  const PathRoots roots{.documentFile = root + "/projA/doc.score"};

  // A plain startsWith() would have turned this into "<PROJECT>:B/kick.wav".
  CHECK(
      relativizeFilePath(root + "/projAB/kick.wav", roots)
      == root + "/projAB/kick.wav");
}

TEST_CASE("Files are compared by content", "[unit][projectfiles]")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const QString root = canonical(tmp);

  write_file(root + "/a.bin", QByteArray(200000, 'x'));
  write_file(root + "/same.bin", QByteArray(200000, 'x'));
  write_file(root + "/different.bin", QByteArray(200000, 'y'));
  write_file(root + "/shorter.bin", QByteArray(100000, 'x'));

  CHECK(sameFileContents(root + "/a.bin", root + "/a.bin"));
  CHECK(sameFileContents(root + "/a.bin", root + "/same.bin"));
  CHECK_FALSE(sameFileContents(root + "/a.bin", root + "/different.bin"));
  CHECK_FALSE(sameFileContents(root + "/a.bin", root + "/shorter.bin"));
  CHECK_FALSE(sameFileContents(root + "/a.bin", root + "/nope.bin"));
}

TEST_CASE("Placement copies a file once, whatever the reference count",
          "[unit][projectfiles]")
{
  QTemporaryDir project, media;
  REQUIRE(project.isValid());
  REQUIRE(media.isValid());

  const QString proj = canonical(project);
  const QString src = canonical(media);
  write_file(src + "/kick.wav", "kick");

  FilePlacement placement{proj};

  const auto first = placement.place(src + "/kick.wav", FileKind::Audio);
  CHECK(first.destination == proj + "/Audio/kick.wav");
  CHECK_FALSE(first.alreadyInProject);
  CHECK_FALSE(first.reused);

  const auto second = placement.place(src + "/kick.wav", FileKind::Audio);
  CHECK(second.destination == first.destination);
  CHECK(second.reused);
}

TEST_CASE("Two different files with the same name do not collide",
          "[unit][projectfiles]")
{
  QTemporaryDir project, media;
  REQUIRE(project.isValid());
  REQUIRE(media.isValid());

  const QString proj = canonical(project);
  const QString src = canonical(media);
  write_file(src + "/kicks/kick.wav", "one");
  write_file(src + "/snares/kick.wav", "two");

  FilePlacement placement{proj};

  const auto a = placement.place(src + "/kicks/kick.wav", FileKind::Audio);
  const auto b = placement.place(src + "/snares/kick.wav", FileKind::Audio);

  CHECK(a.destination == proj + "/Audio/kick.wav");
  CHECK(b.destination == proj + "/Audio/kick (1).wav");
  CHECK(a.destination != b.destination);
}

TEST_CASE("An identical file already collected is reused", "[unit][projectfiles]")
{
  QTemporaryDir project, media;
  REQUIRE(project.isValid());
  REQUIRE(media.isValid());

  const QString proj = canonical(project);
  const QString src = canonical(media);
  write_file(src + "/kick.wav", "kick");
  // As if a previous consolidation had already put it there.
  write_file(proj + "/Audio/kick.wav", "kick");

  FilePlacement placement{proj};
  const auto p = placement.place(src + "/kick.wav", FileKind::Audio);

  CHECK(p.destination == proj + "/Audio/kick.wav");
  CHECK(p.reused);
  CHECK_FALSE(p.alreadyInProject);

  // A file of the same name but different content must not be clobbered.
  write_file(src + "/other/kick.wav", "different");
  FilePlacement other{proj};
  const auto q = other.place(src + "/other/kick.wav", FileKind::Audio);
  CHECK(q.destination == proj + "/Audio/kick (1).wav");
  CHECK_FALSE(q.reused);
}

TEST_CASE("A file already inside the project stays put", "[unit][projectfiles]")
{
  QTemporaryDir project;
  REQUIRE(project.isValid());
  const QString proj = canonical(project);
  write_file(proj + "/somewhere/kick.wav", "kick");

  FilePlacement placement{proj};
  const auto p = placement.place(proj + "/somewhere/kick.wav", FileKind::Audio);

  CHECK(p.alreadyInProject);
  CHECK(p.destination == proj + "/somewhere/kick.wav");
}

TEST_CASE("Placement layout follows the options", "[unit][projectfiles]")
{
  QTemporaryDir project, media;
  REQUIRE(project.isValid());
  REQUIRE(media.isValid());
  const QString proj = canonical(project);
  const QString src = canonical(media);
  write_file(src + "/Kicks/kick.wav", "kick");

  {
    ConsolidateOptions flat{.useKindSubfolders = false};
    FilePlacement p{proj, flat};
    CHECK(p.place(src + "/Kicks/kick.wav", FileKind::Audio).destination
          == proj + "/kick.wav");
  }
  {
    ConsolidateOptions keep{.keepSourceFolderName = true};
    FilePlacement p{proj, keep};
    CHECK(p.place(src + "/Kicks/kick.wav", FileKind::Audio).destination
          == proj + "/Audio/Kicks/kick.wav");
  }
}

TEST_CASE("Materializing creates the file and never overwrites",
          "[unit][projectfiles]")
{
  QTemporaryDir project, media;
  REQUIRE(project.isValid());
  REQUIRE(media.isValid());
  const QString proj = canonical(project);
  const QString src = canonical(media);
  write_file(src + "/kick.wav", "kick");

  QString error;
  const QString dst = proj + "/Audio/kick.wav";
  REQUIRE(materializeFile(src + "/kick.wav", dst, CopyMode::Copy, error));
  CHECK(error.isEmpty());
  CHECK(QFileInfo::exists(dst));
  CHECK(sameFileContents(src + "/kick.wav", dst));

  // Second attempt: refuses rather than destroying whatever is there.
  CHECK_FALSE(materializeFile(src + "/kick.wav", dst, CopyMode::Copy, error));
  CHECK_FALSE(error.isEmpty());

#if !defined(_WIN32)
  const QString link = proj + "/Audio/link.wav";
  REQUIRE(materializeFile(src + "/kick.wav", link, CopyMode::Symlink, error));
  CHECK(QFileInfo{link}.isSymLink());
  CHECK(sameFileContents(src + "/kick.wav", link));
#endif
}

TEST_CASE("A stream url is not a file score can locate", "[unit][projectfiles]")
{
  SECTION("remote schemes")
  {
    CHECK(score::isRemoteUrl("rtsp://cam.local/stream"));
    CHECK(score::isRemoteUrl("udp://239.0.0.1:1234"));
    CHECK(score::isRemoteUrl("srt://host:9000"));
    CHECK(score::isRemoteUrl("http://example.com/a.mp4"));
    CHECK(score::isRemoteUrl("https://example.com/a.mp4"));
    CHECK(score::isRemoteUrl("rtmp://a/b"));
    CHECK(score::isRemoteUrl("RTSP://caps.example/stream"));
  }

  SECTION("file:// still names something local")
  {
    CHECK_FALSE(score::isRemoteUrl("file:///home/me/a.mp4"));
    CHECK_FALSE(score::isRemoteUrl("FILE:///home/me/a.mp4"));
  }

  SECTION("ordinary paths are never urls")
  {
    CHECK_FALSE(score::isRemoteUrl("/home/me/a.mp4"));
    CHECK_FALSE(score::isRemoteUrl("a.mp4"));
    CHECK_FALSE(score::isRemoteUrl("../b/a.mp4"));
    CHECK_FALSE(score::isRemoteUrl(""));
    CHECK_FALSE(score::isRemoteUrl("/dev/video0"));
    CHECK_FALSE(score::isRemoteUrl("<PROJECT>:/media/a.mp4"));
    CHECK_FALSE(score::isRemoteUrl("<LIBRARY>:/media/a.mp4"));
  }

  SECTION("a colon in a name is not a scheme")
  {
    CHECK_FALSE(score::isRemoteUrl("C:/media/a.mp4"));
    CHECK_FALSE(score::isRemoteUrl("/home/me/odd:name/a.mp4"));
    CHECK_FALSE(score::isRemoteUrl("://nothing"));
    CHECK_FALSE(score::isRemoteUrl("my file://a.mp4"));
  }
}

TEST_CASE("A file with companions is placed in a folder of its own",
          "[unit][projectfiles]")
{
  QTemporaryDir project, media;
  REQUIRE(project.isValid());
  REQUIRE(media.isValid());
  const QString proj = canonical(project);
  const QString src = canonical(media);

  const std::vector<QString> samples{"kick.wav", "layers/snare.wav"};
  for(const QString& kit : {QStringLiteral("/a/Kit"), QStringLiteral("/b/Kit")})
  {
    write_file(src + kit + "/drumkit.xml", kit.toUtf8());
    write_file(src + kit + "/kick.wav", "kick");
    write_file(src + kit + "/layers/snare.wav", "snare");
  }
  write_file(src + "/loose/drumkit.xml", "loose");

  FilePlacement placement{proj};
  const auto a = placement.place(src + "/a/Kit/drumkit.xml", FileKind::Data, samples);
  CHECK(a.destination == proj + "/Data/Kit/drumkit.xml");
  CHECK_FALSE(a.reused);

  // Same folder name, other kit: a folder of its own, never shared.
  const auto b = placement.place(src + "/b/Kit/drumkit.xml", FileKind::Data, samples);
  CHECK(b.destination == proj + "/Data/Kit (1)/drumkit.xml");

  // A file without companions still goes flat into the kind folder.
  CHECK(placement.place(src + "/loose/drumkit.xml", FileKind::Data).destination
        == proj + "/Data/drumkit.xml");

  SECTION("a folder holding the same files is reused")
  {
    write_file(proj + "/Data/Kit/drumkit.xml", "/a/Kit");
    write_file(proj + "/Data/Kit/kick.wav", "kick");
    write_file(proj + "/Data/Kit/layers/snare.wav", "snare");

    FilePlacement again{proj};
    const auto p = again.place(src + "/a/Kit/drumkit.xml", FileKind::Data, samples);
    CHECK(p.destination == proj + "/Data/Kit/drumkit.xml");
    CHECK(p.reused);

    // Same drumkit.xml, different sample: not the same kit.
    write_file(src + "/c/Kit/drumkit.xml", "/a/Kit");
    write_file(src + "/c/Kit/kick.wav", "other kick");
    write_file(src + "/c/Kit/layers/snare.wav", "snare");
    FilePlacement other{proj};
    const auto q = other.place(src + "/c/Kit/drumkit.xml", FileKind::Data, samples);
    CHECK(q.destination == proj + "/Data/Kit (1)/drumkit.xml");
    CHECK_FALSE(q.reused);
  }
}

TEST_CASE("Relative paths that stay inside their folder", "[unit][projectfiles]")
{
  CHECK(isContainedRelativePath("kick.wav"));
  CHECK(isContainedRelativePath("layers/snare.wav"));
  CHECK(isContainedRelativePath("layers/../kick.wav"));
  CHECK(isContainedRelativePath("layers\\snare.wav"));

  CHECK_FALSE(isContainedRelativePath(""));
  CHECK_FALSE(isContainedRelativePath("."));
  CHECK_FALSE(isContainedRelativePath(".."));
  CHECK_FALSE(isContainedRelativePath("../kick.wav"));
  CHECK_FALSE(isContainedRelativePath("layers/../../kick.wav"));
  CHECK_FALSE(isContainedRelativePath("..\\kick.wav"));
  CHECK_FALSE(isContainedRelativePath("/abs/kick.wav"));
}

// <PRESET>: paths, relative to the folder of the preset file that stores them.
namespace
{
QByteArray json(const QString& s)
{
  return s.toUtf8();
}
}

TEST_CASE("<PRESET>: is a root of its own", "[unit][projectfiles][preset]")
{
  CHECK(isPresetRelativePath("<PRESET>:kick.wav"));
  CHECK_FALSE(isPresetRelativePath("<PROJECT>:kick.wav"));
  CHECK_FALSE(isPresetRelativePath("kick.wav"));

  // Nothing to resolve it against outside of a preset file: kept, not
  // anchored to the document's folder.
  QTemporaryDir doc;
  REQUIRE(doc.isValid());
  const PathRoots roots{canonical(doc) + "/a.score", canonical(doc)};
  CHECK(locateFilePath("<PRESET>:kick.wav", roots) == "<PRESET>:kick.wav");
  CHECK(locateFilePath("<PRESET>:kick.wav", PathRoots{}) == "<PRESET>:kick.wav");
  CHECK(relativizeFilePath("<PRESET>:kick.wav", roots) == "<PRESET>:kick.wav");
}

TEST_CASE("<PRESET>: paths resolve next to the preset file", "[unit][projectfiles][preset]")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const QString root = canonical(tmp);
  write_file(root + "/kit/kick.wav", "kick");
  write_file(root + "/kit/sub/snare.wav", "snare");
  QDir{}.mkpath(root + "/kit/loops");
  const QString preset = root + "/kit/drums.scp";
  const PathRoots none;

  SECTION("at any depth, in objects and arrays, files and folders")
  {
    const auto data = json(QStringLiteral(
        R"([[0,"<PRESET>:kick.wav","Loop file"],[1,{"String":"<PRESET>:sub/snare.wav"}],)"
        R"({"a":{"b":["<PRESET>:loops","<PRESET>:.","<PRESET>:",3,null,"plain"]}}])"));
    const auto expected = json(QStringLiteral(
        R"([[0,"%1/kit/kick.wav","Loop file"],[1,{"String":"%1/kit/sub/snare.wav"}],)"
        R"({"a":{"b":["%1/kit/loops","%1/kit","%1/kit",3,null,"plain"]}}])")
                                   .arg(root));
    CHECK(resolvePresetPaths(data, preset, none) == expected);
  }

  SECTION("as a library path when the preset is in the library")
  {
    const PathRoots lib{{}, root};
    CHECK(
        resolvePresetPaths(R"(["<PRESET>:sub/snare.wav"])", preset, lib)
        == R"(["<LIBRARY>:kit/sub/snare.wav"])");
  }

  SECTION("whatever the separators of the file")
  {
    CHECK(
        resolvePresetPaths(R"(["<PRESET>:sub\\snare.wav"])", preset, none)
        == json(QStringLiteral(R"(["%1/kit/sub/snare.wav"])").arg(root)));
  }

  SECTION("out of the folder when it says so")
  {
    CHECK(
        resolvePresetPaths(R"(["<PRESET>:../other.wav"])", preset, none)
        == json(QStringLiteral(R"(["%1/other.wav"])").arg(root)));
  }

  SECTION("a file that is missing is still named")
  {
    CHECK(
        resolvePresetPaths(R"(["<PRESET>:gone.wav"])", preset, none)
        == json(QStringLiteral(R"(["%1/kit/gone.wav"])").arg(root)));
  }

  SECTION("data with none is returned byte for byte")
  {
    for(const QByteArray& data :
        {QByteArray(R"( [ [0 , "/abs/kick.wav" ] ,  {"k" : 1.50} ] )"),
         QByteArray(R"({"<PRESET>:key":"value"})"), QByteArray("not json <PRESET>:x"),
         QByteArray("\x01\x00\xff", 3), QByteArray()})
    {
      INFO(data.toStdString());
      CHECK(resolvePresetPaths(data, preset, none) == data);
    }
  }
}

TEST_CASE("Paths next to a preset file become <PRESET>:", "[unit][projectfiles][preset]")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const QString root = canonical(tmp);
  write_file(root + "/kit/kick.wav", "kick");
  write_file(root + "/kit/sub/snare.wav", "snare");
  write_file(root + "/kit2/hat.wav", "hat");
  write_file(root + "/other.wav", "other");
  QDir{}.mkpath(root + "/kit/loops");
  const QString preset = root + "/kit/drums.scp";
  const PathRoots roots{root + "/project.score", root + "/lib"};

  const auto relativize = [&](const QString& value, const PathRoots& r) {
    const auto data = json(QStringLiteral(R"([[0,"%1"]])").arg(value));
    const auto out = relativizePresetPaths(data, preset, r);
    return QString::fromUtf8(out.mid(5, out.size() - 8));
  };

  SECTION("files and folders in the folder, at any depth")
  {
    CHECK(relativize(root + "/kit/kick.wav", roots) == "<PRESET>:kick.wav");
    CHECK(relativize(root + "/kit/sub/snare.wav", roots) == "<PRESET>:sub/snare.wav");
    CHECK(relativize(root + "/kit/loops", roots) == "<PRESET>:loops");
    CHECK(relativize(root + "/kit", roots) == "<PRESET>:.");

    const auto data = json(QStringLiteral(
        R"({"a":[1,{"b":"%1/kit/kick.wav"},["%1/other.wav"]],"c":"%1/kit/sub"})")
                               .arg(root));
    CHECK(
        relativizePresetPaths(data, preset, roots)
        == json(QStringLiteral(
                    R"({"a":[1,{"b":"<PRESET>:kick.wav"},["%1/other.wav"]],"c":"<PRESET>:sub"})")
                    .arg(root)));
  }

  SECTION("whatever root the document stores them with")
  {
    CHECK(relativize("<PROJECT>:kit/kick.wav", roots) == "<PRESET>:kick.wav");
    const PathRoots lib{{}, root};
    CHECK(relativize("<LIBRARY>:kit/sub/snare.wav", lib) == "<PRESET>:sub/snare.wav");
  }

  SECTION("and nothing else")
  {
    const QStringList values{
        root + "/other.wav",
        root + "/kit/../other.wav",
        root + "/kit2/hat.wav",
        root + "/kit/missing.wav",
        "kick.wav",
        "kit/kick.wav",
        "<PRESET>:kick.wav",
        "<LIBRARY>:kit/kick.wav",
        "file:///kick.wav",
        "plain text"};
    for(const QString& value : values)
    {
      INFO(value.toStdString());
      const auto data = json(QStringLiteral(R"([[0, "%1" ] ])").arg(value));
      // Byte for byte: not even written again.
      CHECK(relativizePresetPaths(data, preset, roots) == data);
    }
  }

  SECTION("data that is not JSON is returned byte for byte")
  {
    for(const QByteArray& data :
         {QByteArray("not json /kit/kick.wav"), QByteArray("\x01\x00\xff", 3), QByteArray()})
      CHECK(relativizePresetPaths(data, preset, roots) == data);
  }

#if !defined(_WIN32)
  SECTION("through symbolic links")
  {
    // A link in the folder to a file elsewhere: it travels with the folder.
    REQUIRE(QFile::link(root + "/other.wav", root + "/kit/linked.wav"));
    CHECK(relativize(root + "/kit/linked.wav", roots) == "<PRESET>:linked.wav");

    // The folder through another name.
    REQUIRE(QFile::link(root + "/kit", root + "/alias"));
    CHECK(relativize(root + "/alias/kick.wav", roots) == "<PRESET>:kick.wav");
    const auto data = json(QStringLiteral(R"(["%1/kit/sub/snare.wav"])").arg(root));
    CHECK(
        relativizePresetPaths(data, root + "/alias/drums.scp", roots)
        == R"(["<PRESET>:sub/snare.wav"])");
  }
#endif

  SECTION("back and forth, and to where the folder has gone")
  {
    const auto data = json(QStringLiteral(R"([[0,"%1/kit/kick.wav"]])").arg(root));
    const auto stored = relativizePresetPaths(data, preset, roots);
    CHECK(stored == R"([[0,"<PRESET>:kick.wav"]])");
    CHECK(resolvePresetPaths(stored, preset, PathRoots{}) == data);

    REQUIRE(QDir{}.rename(root + "/kit", root + "/moved"));
    CHECK(
        resolvePresetPaths(stored, root + "/moved/drums.scp", PathRoots{})
        == json(QStringLiteral(R"([[0,"%1/moved/kick.wav"]])").arg(root)));
  }
}

TEST_CASE("The way from a folder to a file", "[unit][projectfiles][preset]")
{
  const auto way = [](const QString& path, const QString& folder) {
    return relativePath(path, folder).value_or(QStringLiteral("none"));
  };
  CHECK(way("/a/b/kick.wav", "/a/b") == "kick.wav");
  CHECK(way("/a/b/c/kick.wav", "/a/b") == "c/kick.wav");
  CHECK(way("/a/kick.wav", "/a/b") == "../kick.wav");
  CHECK(way("/x/kick.wav", "/a/b") == "../../x/kick.wav");
  CHECK(way("/a/bc/kick.wav", "/a/b") == "../bc/kick.wav");
  CHECK(way("/kick.wav", "/") == "kick.wav");
  CHECK(way("/a/b", "/a/b") == ".");
  CHECK(way("/a", "/a/b") == "..");

  // Windows, whatever this runs on
  CHECK(way("C:/a/kick.wav", "C:/a/b") == "../kick.wav");
  CHECK(way("c:/a/kick.wav", "C:/a/b") == "../kick.wav");
  CHECK(way("C:/kick.wav", "C:/") == "kick.wav");
  CHECK(way("D:/a/kick.wav", "C:/a/b") == "none");
  CHECK(way("//nas/sounds/a/kick.wav", "//nas/sounds/b") == "../a/kick.wav");
  CHECK(way("//nas/sounds/kick.wav", "//nas/presets") == "none");
  CHECK(way("//nas/sounds/kick.wav", "C:/a") == "none");
}

TEST_CASE("A preset names files out of its folder", "[unit][projectfiles][preset]")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const QString root = canonical(tmp);
  write_file(root + "/sounds/kick.wav", "kick");
  QDir{}.mkpath(root + "/library/presets");
  const QString preset = root + "/library/presets/drums.scp";

  const auto stored = presetPathTo(root + "/sounds/kick.wav", preset);
  CHECK(stored == "<PRESET>:../../sounds/kick.wav");
  const auto data = json(QStringLiteral(R"(["%1"])").arg(stored));
  CHECK(
      resolvePresetPaths(data, preset, PathRoots{})
      == json(QStringLiteral(R"(["%1/sounds/kick.wav"])").arg(root)));
  CHECK(resolvePresetPath(stored, preset) == QString{root + "/sounds/kick.wav"});
  CHECK_FALSE(resolvePresetPath(root + "/sounds/kick.wav", preset).has_value());

#if !defined(_WIN32)
  // Read from the real folder, whichever way it is written
  REQUIRE(QDir{}.mkpath(root + "/a/b/c"));
  REQUIRE(QFile::link(root + "/library/presets", root + "/a/b/c/alias"));
  CHECK(presetPathTo(root + "/sounds/kick.wav", root + "/a/b/c/alias/drums.scp") == stored);
#endif
}
