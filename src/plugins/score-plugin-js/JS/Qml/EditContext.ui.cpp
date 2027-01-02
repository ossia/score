#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>

#include <Effect/EffectLayer.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>

#include <JS/Qml/EditContext.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/tools/std/StringHash.hpp>
#include <score/widgets/DoubleSlider.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentView.hpp>

#include <ossia/detail/hash_map.hpp>

#include <QDialog>
#include <QFormLayout>
#include <QJSValue>
#include <QtWidgets>

namespace JS
{

void EditJsContext::zoom(double zx, double zy)
{
  auto doc = ctx();
  if(!doc)
    return;


  auto* view = doc->document.view();
  if(!view)
    return;
  auto main_view
      = qobject_cast<Scenario::ScenarioDocumentView*>(&view->viewDelegate());
  if(!main_view)
    return;

  main_view->zoom(zx, zy);
}

void EditJsContext::scroll(double dx, double dy)
{
  auto doc = readCtx();
  if(!doc)
    return;


  auto* view = doc->document.view();
  if(!view)
    return;
  auto main_view
      = qobject_cast<Scenario::ScenarioDocumentView*>(&view->viewDelegate());
  if(!main_view)
    return;

  main_view->scroll(dx, dy);
}

bool EditJsContext::hasProcessUI(QObject* process)
{
  process = unwrap(process);
  auto doc = readCtx();
  if(!doc)
    return false;
  auto* proc = expect<Process::ProcessModel>(process, "hasProcessUI", "a process");
  if(!proc)
    return false;

  auto& facts = doc->app.interfaces<Process::LayerFactoryList>();
  auto fact = facts.findDefaultFactory(*proc);
  return fact && fact->hasExternalUI(*proc, *doc);
}

void EditJsContext::showProcessUI(QObject* process, bool show)
{
  process = unwrap(process);
  auto doc = readCtx();
  if(!doc)
    return;
  auto* proc = expect<Process::ProcessModel>(process, "showProcessUI", "a process");
  if(!proc)
    return;

  Process::setupExternalUI(*proc, *doc, show);
}

bool EditJsContext::hasProcessScriptEditor(QObject* process)
{
  process = unwrap(process);
  auto* proc = expect<Process::ProcessModel>(process, "hasProcessScriptEditor", "a process");
  if(!proc)
    return false;

  return bool(proc->flags() & Process::ProcessFlags::ScriptEditingSupported);
}

void EditJsContext::showProcessScriptEditor(QObject* process, bool show)
{
  process = unwrap(process);
  auto doc = readCtx();
  if(!doc)
    return;
  auto* proc = expect<Process::ProcessModel>(process, "showProcessScriptEditor", "a process");
  if(!proc)
    return;

  Process::setupScriptUI(*proc, *doc, show);
}

void EditJsContext::setProcessScriptEditorPlacement(QObject* process, QString placement)
{
  process = unwrap(process);
  auto doc = readCtx();
  if(!doc)
    return;
  if(auto* proc = qobject_cast<Process::ProcessModel*>(process))
    Process::moveProcessUI(*proc, *doc, Process::ProcessUIKind::ScriptEditor, placement);
}

void EditJsContext::setProcessUIPlacement(QObject* process, QString placement)
{
  process = unwrap(process);
  auto doc = readCtx();
  if(!doc)
    return;
  if(auto* proc = qobject_cast<Process::ProcessModel*>(process))
    Process::moveProcessUI(*proc, *doc, Process::ProcessUIKind::ExternalUI, placement);
}

QVariant EditJsContext::prompt(QVariant v)
{
  qDebug() << v;
  QJSValue val = v.value<QJSValue>();

  auto res = val.toVariant();
  auto map = res.toMap();
  QString title = map["title"].toString();
  QList<QVariant> widgs = map["widgets"].toList();
  if(widgs.empty())
  {
    return QVariant{};
  }

  auto dial = new QDialog{};
  auto ml = new QVBoxLayout{};
  dial->setLayout(ml);

  auto lay = new QFormLayout;
  ml->addLayout(lay, 5);

  auto btn = new QDialogButtonBox{
      QDialogButtonBox::Ok | QDialogButtonBox::Cancel, Qt::Horizontal, dial};
  connect(btn, &QDialogButtonBox::accepted, dial, &QDialog::accept);
  connect(btn, &QDialogButtonBox::rejected, dial, &QDialog::reject);
  ml->addWidget(btn);

  // We have a function that creates a widget.
  // This function returns another function which we store and will
  // give us the content / state of the widget after the dialog's executed.
  using result_func = std::function<QVariant()>;

  ossia::hash_map<QString, std::function<result_func(QVariantMap&)>> factories;
  factories["slider"] = [=](QVariantMap& v) -> result_func {
    auto min = v["min"].toDouble();
    auto max = v["max"].toDouble();
    if(min == v["min"].toInt() && max == v["max"].toInt())
    {
      auto widget = new QSlider{Qt::Horizontal, dial};
      widget->setRange(min, max);
      if(auto init = v["init"]; init.isValid())
        widget->setValue(init.toInt());
      lay->addRow(v["name"].toString(), widget);
      return [=] { return widget->value(); };
    }
    else
    {
      auto widget = new score::DoubleSlider{Qt::Horizontal, dial};
      if(auto init = v["init"]; init.isValid())
      {
        if(max > min)
        {
          widget->setValue((init.toDouble() - min) / (max - min));
        }
        widget->setRange(min, max, init.toDouble());
      }
      else
      {
        widget->setRange(min, max, min);
      }
      lay->addRow(v["name"].toString(), widget);
      return [=] { return min + widget->value() * (max - min); };
    }
  };
  factories["spinbox"] = [=](QVariantMap& v) -> result_func {
    auto min = v["min"].toDouble();
    auto max = v["max"].toDouble();
    if(min == v["min"].toInt() && max == v["max"].toInt())
    {
      auto widget = new QSpinBox{dial};
      widget->setRange(min, max);
      if(auto init = v["init"]; init.isValid())
        widget->setValue(init.toInt());
      lay->addRow(v["name"].toString(), widget);
      return [=] { return widget->value(); };
    }
    else
    {
      auto widget = new QDoubleSpinBox{dial};
      widget->setRange(min, max);
      if(auto init = v["init"]; init.isValid())
        widget->setValue(init.toDouble());
      lay->addRow(v["name"].toString(), widget);
      return [=] { return widget->value(); };
    }
  };
  factories["checkbox"] = [=](QVariantMap& v) {
    auto widget = new QCheckBox{dial};
    if(auto init = v["init"].toBool())
      widget->setChecked(init);
    lay->addRow(v["name"].toString(), widget);
    return [=] { return widget->isChecked(); };
  };
  factories["lineedit"] = [=](QVariantMap& v) {
    auto widget = new QLineEdit{dial};
    if(auto str = v["init"].toString(); !str.isEmpty())
      widget->setText(str);
    lay->addRow(v["name"].toString(), widget);
    return [=] { return widget->text(); };
  };
  factories["textfield"] = [=](QVariantMap& v) {
    auto widget = new QPlainTextEdit{dial};
    if(auto str = v["init"].toString(); !str.isEmpty())
      widget->setPlainText(str);
    lay->addRow(v["name"].toString(), widget);
    return [=] { return widget->document()->toPlainText(); };
  };

  std::vector<result_func> results;
  for(const QVariant& ww : widgs)
  {
    auto w = ww.toMap();
    if(auto it = factories.find(w["type"].toString()); it != factories.end())
    {
      auto& func = it->second;
      results.push_back(func(w));
    }
  }

  auto r = dial->exec();
  if(r == QDialog::Rejected)
    return {};

  QVariantList final_results;
  for(const auto& res : results)
  {
    if(res)
    {
      final_results.push_back(res());
    }
  }
  return final_results;
}
}
