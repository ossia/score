#include "ShadertoyImport.hpp"

#include <Library/LibrarySettings.hpp>

#include <score/application/GUIApplicationContext.hpp>

#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include <isf.hpp>

namespace Gfx
{

QString shadertoyFileName(const QString& name)
{
  QString base = name.trimmed();
  for(QChar& c : base)
    if(QStringLiteral("/\\:*?\"<>|").contains(c) || c.category() == QChar::Other_Control)
      c = QLatin1Char('_');
  while(base.startsWith(QLatin1Char('.')))
    base.remove(0, 1);
  base = base.trimmed();
  if(base.isEmpty())
    return {};
  return base + QStringLiteral(".fs");
}

ShadertoyImport
importShadertoy(const QString& code, const QString& name, const QString& folder)
{
  const QString file = shadertoyFileName(name);
  if(file.isEmpty())
    return {{}, QObject::tr("The shader needs a name.")};

  if(!code.contains(QStringLiteral("mainImage")))
    return {
        {}, QObject::tr("This code has no mainImage function. Paste the code of the "
                        "shader's Image tab.")};

  std::string isf;
  try
  {
    isf::parser p{
        {}, code.trimmed().toStdString(), 450, isf::parser::ShaderType::ShaderToy};
    isf = p.write_isf();
  }
  catch(const std::exception& e)
  {
    return {{}, QObject::tr("The shader could not be converted: %1").arg(e.what())};
  }

  QDir dir{folder};
  if(!dir.mkpath(QStringLiteral(".")))
    return {{}, QObject::tr("The folder %1 could not be created.").arg(folder)};

  QFile f{dir.filePath(file)};
  if(!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
    return {{}, QObject::tr("%1 could not be written: %2").arg(f.fileName(), f.errorString())};
  f.write(isf.data(), isf.size());
  return {f.fileName(), {}};
}

QString shadertoyImportFolder()
{
  return score::GUIAppContext().settings<Library::Settings::Model>().getUserLibraryPath()
         + QStringLiteral("/shaders/Shadertoy");
}

void showShadertoyImportDialog(QWidget* parent)
{
  QDialog dialog{parent};
  dialog.setWindowTitle(QObject::tr("Import a Shadertoy shader"));
  dialog.resize(720, 560);

  auto* layout = new QVBoxLayout{&dialog};
  auto* help = new QLabel{
      QObject::tr("Paste the code of the shader's Image tab. If the shader has a Common "
                  "tab, paste that code above it. Shaders with Buffer, Sound or Cubemap "
                  "tabs are not supported.\n"
                  "The shader is saved as an ISF file in %1, and appears in the process "
                  "library.")
          .arg(QDir::toNativeSeparators(shadertoyImportFolder())),
      &dialog};
  help->setWordWrap(true);
  help->setTextInteractionFlags(Qt::TextSelectableByMouse);
  layout->addWidget(help);

  auto* form = new QFormLayout;
  auto* name = new QLineEdit{&dialog};
  name->setPlaceholderText(QObject::tr("Name of the shader in the library"));
  form->addRow(QObject::tr("Name"), name);
  layout->addLayout(form);

  auto* code = new QPlainTextEdit{&dialog};
  code->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
  code->setLineWrapMode(QPlainTextEdit::NoWrap);
  code->setPlaceholderText(QStringLiteral(
      "void mainImage(out vec4 fragColor, in vec2 fragCoord)\n{\n  ...\n}"));
  layout->addWidget(code, 1);

  auto* buttons
      = new QDialogButtonBox{QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog};
  buttons->button(QDialogButtonBox::Ok)->setText(QObject::tr("Import"));
  layout->addWidget(buttons);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
    const QString folder = shadertoyImportFolder();
    const QString file = shadertoyFileName(name->text());
    if(!file.isEmpty() && QDir{folder}.exists(file))
    {
      const auto answer = QMessageBox::question(
          &dialog, QObject::tr("Import a Shadertoy shader"),
          QObject::tr("%1 already exists in the library. Replace it?").arg(file));
      if(answer != QMessageBox::Yes)
        return;
    }

    const auto res = importShadertoy(code->toPlainText(), name->text(), folder);
    if(!res.error.isEmpty())
    {
      QMessageBox::warning(&dialog, QObject::tr("Import a Shadertoy shader"), res.error);
      return;
    }

    score::GUIAppContext().settings<Library::Settings::Model>().rescanLibrary();
    dialog.accept();
  });

  name->setFocus();
  dialog.exec();
}
}
