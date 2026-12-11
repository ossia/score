#include "ModelBrowser.hpp"
#include "ModelCatalog.hpp"
#include <Library/Catalog/Release.hpp>
#include <Library/LibrarySettings.hpp>
#include <Process/Drop/DeferredFileDrop.hpp>
#include <Process/PresetTree.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>
#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/selection/SelectionStack.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDynamicPropertyChangeEvent>
#include <QDateTime>
#include <QDir>
#include <QJsonArray>
#include <QFileDialog>
#include <QFormLayout>
#include <QMenu>
#include <QLabel>
#include <QLineEdit>
#include <QHeaderView>
#include <QLocale>
#include <QMessageBox>
#include <QTableView>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QThreadPool>
#include <QToolButton>
#include <QUuid>
#include <QUrlQuery>
#include <QVBoxLayout>

#include <algorithm>
#include <nano_observer.hpp>
#include <tuple>
#include <utility>

namespace Library
{
namespace
{
using namespace Catalog;
constexpr auto localCatalogKey = "Discover/TrustedLocalModelCatalog";
constexpr auto packageSourceKey = "Discover/ModelPackagesSource";
enum class Job { Idle, Load, Refresh, Estimate, EstimateRepair, Install, Verify, External, Repair, Apply, Remove };
QString sizeText(qint64 bytes) { return QLocale().formattedDataSize(bytes); }
QString keyText(const UuidKey<Process::ProcessModel>& key)
{
  const auto bytes = QByteArray::fromRawData(reinterpret_cast<const char*>(key.impl().begin()), 16);
  return QUuid::fromRfc4122(bytes).toString(QUuid::WithoutBraces);
}

class Manifest final : public QAbstractTableModel
{
public:
  explicit Manifest(QJsonArray files, QObject* parent)
      : QAbstractTableModel{parent}, members(std::move(files)) { }
  int rowCount(const QModelIndex& p) const override { return p.isValid() ? 0 : int(members.size()); }
  int columnCount(const QModelIndex& p) const override { return p.isValid() ? 0 : 5; }
  QVariant headerData(int section, Qt::Orientation orientation, int role) const override
  {
    if(orientation != Qt::Horizontal || role != Qt::DisplayRole)
      return QAbstractTableModel::headerData(section,orientation,role);
    switch(section)
    {
      case 0: return tr("Layout path");
      case 1: return tr("Bytes");
      case 2: return tr("Package source");
      case 3: return tr("Remote source");
      case 4: return tr("SHA-256");
    }
    return {};
  }
  QVariant data(const QModelIndex& i, int role) const override
  {
    if(!i.isValid() || (role != Qt::DisplayRole && role != Qt::ToolTipRole)) return {};
    const auto o = members.at(i.row()).toObject();
    switch(i.column())
    {
      case 0: return o.value("path").toString();
      case 1: return o.value("size").toInteger();
      case 2: return o.value("source").toString();
      case 3: return o.contains("archive") ? o.value("archive").toObject().value("url").toString()
                                          : o.value("url").toString(tr("None"));
      case 4: return o.value("sha256").toString();
    }
    return {};
  }
private:
  QJsonArray members;
};

class Browser final : public QWidget, public Nano::Observer
{
public:
  Browser(const score::GUIApplicationContext& app, QWidget* parent)
      : QWidget{parent}, ctx{app}, settings{app.settings<Settings::Model>()}, factories{app.interfaces<Process::ProcessFactoryList>()}
  {
    setObjectName("discoverModelBrowser");
    workers.setMaxThreadCount(1);
    rows.pendingPreset = [this](int i) {
      const QPersistentModelIndex item = rows.index(i, Rows::Name);
      return Process::makeDeferredFileDrop(*this, QStringLiteral("scp"),
          [this, item](Process::FileDropReady ready) {
            if(!item.isValid() || !rows.items[item.row()].canPreparePreset()) return;
            start(rows.items[item.row()].current ? Job::Verify : Job::Estimate,
                  item.row(), std::move(ready));
          });
    };
    auto* layout = new QVBoxLayout{this};
    layout->setContentsMargins(0, 0, 0, 0);
    auto* top = new QHBoxLayout;
    layout->addLayout(top);
    query.setObjectName("modelQuery");
    query.setPlaceholderText(tr("Search presets and datasets"));
    query.setAccessibleName(tr("Search the catalog"));
    query.setClearButtonEnabled(true);
    top->addWidget(&query, 1);
    filters.setText(tr("Filters"));
    filters.setCheckable(true);
    filters.setObjectName("modelOptions");
    top->addWidget(&filters);
    layout->addWidget(&options);
    auto* form = new QFormLayout{&options};
    form->setContentsMargins(0, 0, 0, 0);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    options.hide();
    connect(&filters, &QToolButton::toggled, &options, &QWidget::setVisible);
    kind.setObjectName("modelKind");
    kind.addItem(tr("All kinds"), "");
    for(auto k : {"preset", "dataset", "candidate"}) kind.addItem(QString::fromLatin1(k), k);
    availability.setObjectName("modelAvailability");
    availability.addItems({tr("Any availability"), tr("Managed locally"), tr("Not managed"),
                           tr("Blocked or needs repair"), tr("Missing process plug-in"), tr("Matches selection")});
    form->addRow(tr("Kind"), &kind);
    form->addRow(tr("Availability"), &availability);
    mode.setObjectName("modelMode"); input.setObjectName("modelInput");
    form->addRow(tr("Mode"), &mode); form->addRow(tr("Input"), &input);
    maxDownload.setObjectName("modelDownloadLimit");
    maxDownload.addItem(tr("Any download size"), -1);
    maxDownload.addItem(tr("No download"), 0);
    maxDownload.addItem(tr("Up to 100 MiB"), 100 * 1024 * 1024);
    maxDownload.addItem(tr("Up to 1 GiB"), 1024 * 1024 * 1024);
    maxDownload.setToolTip(tr("Shows installed items and items with a checked download size."));
    form->addRow(tr("Transfer"), &maxDownload);
    knownRights.setText(tr("Known license terms")); knownRights.setObjectName("modelKnownLicense");
    observed.setText(tr("Output observed")); observed.setObjectName("modelObserved");
    form->addRow(&knownRights);
    form->addRow(&observed);
    sources.setObjectName("modelSourcesDialog");
    sources.setWindowTitle(tr("Catalog sources"));
    auto* paths = new QFormLayout{&sources};
    paths->setRowWrapPolicy(QFormLayout::WrapLongRows);
    catalogPath.setObjectName("modelCatalogPath");
    catalogPath.setPlaceholderText(tr("Bundled or signed offline catalog"));
    catalogPath.setToolTip(tr("Enter the path of a catalog you trust, or clear to use score's catalog."));
    sourcePath.setObjectName("modelSourcePackages");
    sourcePath.setPlaceholderText(settings.getPackagesPath());
    for(auto [edit, label, key] : {std::tuple{&catalogPath, tr("Catalog"), "modelChooseCatalog"},
                                  std::tuple{&sourcePath, tr("Packages source"), "modelChooseSource"}})
    {
      auto* line = new QHBoxLayout;
      line->addWidget(edit, 1);
      auto* choose = new QToolButton; choose->setText(tr("Browse…")); choose->setObjectName(key);
      line->addWidget(choose); paths->addRow(label, line);
      connect(choose, &QToolButton::clicked, this, [this, edit] {
        const bool catalog = edit == &catalogPath;
        const auto path = catalog ? QFileDialog::getOpenFileName(this, tr("Choose a trusted local catalog"), edit->text(), tr("JSON catalogs (*.json)"))
             : QFileDialog::getExistingDirectory(this, tr("Choose a packages source folder"), packages());
        if(!path.isEmpty()) { edit->setText(path); pathsChanged(); }
      });
      connect(edit, &QLineEdit::returnPressed, this, [this] { pathsChanged(); });
    }
    refresh.setText(tr("Refresh signed catalog")); refresh.setObjectName("modelRefreshCatalog");
    refreshReason = CatalogRelease::updateUnavailableReason();
    refresh.setToolTip(refreshReason); paths->addRow(&refresh);
    connect(&refresh, &QPushButton::clicked, this, [this] { load(true); });
    scope.setObjectName("modelClearProcessFilter"); scope.hide(); layout->addWidget(&scope);
    connect(&scope, &QPushButton::clicked, this, [this] {
      setProperty("discoverFactoryFilter", {}); setProperty("discoverEffectFilter", {});
    });
    auto* summary = new QHBoxLayout;
    count.setObjectName("modelCount"); summary->addWidget(&count,1);
    auto* sourcesButton = new QToolButton;
    sourcesButton->setObjectName("modelSources");
    sourcesButton->setText(tr("Sources…"));
    summary->addWidget(sourcesButton);
    connect(sourcesButton, &QToolButton::clicked, this, [this] { sources.show(); sources.raise(); });
    layout->addLayout(summary);
    inspector.setObjectName("modelDetailsDialog");
    auto* report = new QVBoxLayout{&inspector};
    details.setObjectName("modelDetails"); details.setReadOnly(true);
    details.setAccessibleName(tr("Item details"));
    report->addWidget(&details, 1);
    files.setText(tr("View files…")); files.setObjectName("modelFiles");
    report->addWidget(&files, 0, Qt::AlignLeft);
    inspector.resize(520, 440);
    connect(&files, &QPushButton::clicked, this, [this] {
      auto* r = selected(); if(!r) return;
      auto* dialog = new QDialog{&inspector};
      dialog->setAttribute(Qt::WA_DeleteOnClose);
      dialog->setWindowTitle(tr("Files: %1").arg(r->name));
      auto* table = new QTableView{dialog};
      table->setObjectName("modelFileList");
      table->setModel(new Manifest{r->item.value("members").toArray(),table});
      table->setColumnWidth(0,260);
      table->setColumnWidth(2,260);
      (new QVBoxLayout{dialog})->addWidget(table);
      dialog->resize(780,360);
      dialog->show();
    });
    list.setObjectName("modelResults"); list.setDragEnabled(true);
    list.setSelectionBehavior(QAbstractItemView::SelectRows);
    list.setSelectionMode(QAbstractItemView::SingleSelection);
    list.setShowGrid(false);
    list.verticalHeader()->hide();
    list.verticalHeader()->setDefaultSectionSize(list.fontMetrics().height() + 6);
    list.setDragDropMode(QAbstractItemView::DragOnly); list.setDefaultDropAction(Qt::CopyAction);
    proxy.setSourceModel(&rows); list.setModel(&proxy); layout->addWidget(&list, 1);
    list.setAccessibleName(tr("Catalog results"));
    auto* header = list.horizontalHeader();
    header->setSectionResizeMode(Rows::Name, QHeaderView::Stretch);
    list.setColumnWidth(Rows::Kind, list.fontMetrics().horizontalAdvance(QStringLiteral("candidate")) + 24);
    list.setColumnWidth(Rows::Package, list.fontMetrics().horizontalAdvance(QStringLiteral("models-presets")) + 24);
    proxy.setSortCaseSensitivity(Qt::CaseInsensitive);
    list.sortByColumn(Rows::Name, Qt::AscendingOrder);
    list.setSortingEnabled(true);
    for(auto* label : {&title, &facts, &hint})
    {
      label->setTextFormat(Qt::PlainText);
      label->setWordWrap(true);
      label->setTextInteractionFlags(Qt::TextSelectableByMouse);
      layout->addWidget(label);
    }
    title.setObjectName("modelItemName");
    auto bold = title.font(); bold.setBold(true); title.setFont(bold);
    facts.setObjectName("modelSummary");
    hint.setObjectName("modelNextStep");
    auto* actions = new QHBoxLayout; layout->addLayout(actions);
    primary.setObjectName("modelPrimaryAction");
    primary.setToolButtonStyle(Qt::ToolButtonTextOnly);
    actions->addWidget(&primary);
    moreActions.setObjectName("modelActions");
    moreActions.setText(tr("More"));
    moreActions.setAccessibleName(tr("More item actions"));
    moreActions.setPopupMode(QToolButton::InstantPopup);
    moreActions.setMenu(&menu);
    actions->addWidget(&moreActions);
    actions->addStretch();
    inspect.setObjectName("modelInspect"); inspect.setText(tr("Details…"));
    actions->addWidget(&inspect);
    connect(&inspect, &QToolButton::clicked, this, [this] {
      inspector.show(); inspector.raise(); renderReport();
    });
    auto add = [&](QAction& a, const char* name, QString text, auto fn) {
      a.setObjectName(name); a.setText(text); menu.addAction(&a);
      connect(&a, &QAction::triggered, this, fn);
    };
    add(estimate, "modelEstimate", tr("Check install size"), [this] { start(Job::Estimate); });
    add(install, "modelInstall", {}, [this] { start(Job::Install); });
    add(external, "modelUsePack", tr("Use existing pack"), [this] { start(Job::External); });
    add(verify, "modelVerify", tr("Verify files"), [this] { start(Job::Verify); });
    add(repair, "modelRepair", {}, [this] {
      auto* r = selected();
      if(r) start(r->repairPlan && r->repairPlan->error.isEmpty() ? Job::Repair : Job::EstimateRepair);
    });
    add(remove, "modelRemove", tr("Remove installed files…"), [this] {
      if(!selected()) return;
      const auto id = selected()->id;
      const auto prompt = tr("Remove the managed publication for %1 and its unused downloaded files? Your original pack is not removed.").arg(selected()->name);
      if(QMessageBox::question(this, tr("Remove managed item"), prompt) == QMessageBox::Yes
         && selected() && id == selected()->id)
        start(Job::Remove);
    });
    add(apply, "modelApply", tr("Apply to selection"), [this] { start(Job::Apply); });
    add(media, "modelOpenMedia", tr("Open sample"), [this] {
      const auto path = mediaPath();
      if(path.isEmpty() || !QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
        status.setText(tr("The sample is unavailable or no application could open it."));
    });
    add(reveal, "modelReveal", tr("Show in folder"), [this] {
      if(auto r = selected(); r && !r->verified.isEmpty())
      {
        QFileInfo f{r->verified};
        if(!f.exists() || !QDesktopServices::openUrl(QUrl::fromLocalFile(f.isDir() ? f.absoluteFilePath() : f.absolutePath())))
          status.setText(tr("Could not reveal the verified local item."));
      }
    });
    cancel.setObjectName("modelCancel"); cancel.setText(tr("Cancel operation")); layout->addWidget(&cancel);
    connect(&cancel, &QPushButton::clicked, this, [this] { stop.request_stop(); cancel.setEnabled(false); status.setText(tr("Cancelling…")); });
    web.setObjectName("modelWebSearch"); web.setText(tr("Search Hugging Face in browser…")); layout->addWidget(&web);
    connect(&web, &QPushButton::clicked, this, [this] {
      QUrl u{kind.currentData().toString() == "dataset" ? QStringLiteral("https://huggingface.co/datasets") : QStringLiteral("https://huggingface.co/models")};
      QUrlQuery q; q.addQueryItem("search", query.text().trimmed()); u.setQuery(q); QDesktopServices::openUrl(u);
    });
    status.setObjectName("modelStatus"); status.setTextFormat(Qt::PlainText); status.setWordWrap(true); layout->addWidget(&status);
    for(auto box : {&kind, &mode, &input, &availability, &maxDownload})
      connect(box, &QComboBox::currentIndexChanged, this, [this] { filter(); });
    connect(&query, &QLineEdit::textChanged, this, [this] { filter(); });
    connect(&knownRights, &QCheckBox::toggled, this, [this] { filter(); });
    connect(&observed, &QCheckBox::toggled, this, [this] { filter(); });
    auto detailsChanged = [this] { ++rowEpoch; };
    connect(&rows, &QAbstractItemModel::modelReset, this, detailsChanged);
    connect(&rows, &QAbstractItemModel::dataChanged, this, detailsChanged);
    connect(list.selectionModel(), &QItemSelectionModel::currentRowChanged, this, [this] { ++selectionEpoch; display(); });
    connect(&ctx.docManager, &score::DocumentManager::documentChanged, this, [this](score::Document* d) { bindDocument(d); });
    factories.added.connect<&Browser::factoryAdded>(*this);
    bindDocument(ctx.docManager.currentDocument());
    catalogPath.setText(QSettings{}.value(localCatalogKey).toString());
    sourcePath.setText(QSettings{}.value(packageSourceKey).toString());
    connect(&settings, &Settings::Model::RootPathChanged, this, [this] {
      sourcePath.setPlaceholderText(settings.getPackagesPath()); rows.replace({}); load(false);
    });
    pathsChanged(false);
  }
  ~Browser() override { stop.request_stop(); workers.clear(); workers.waitForDone(); }

private:
  bool event(QEvent* e) override
  {
    if(e->type() == QEvent::DynamicPropertyChange)
    {
      const auto key = static_cast<QDynamicPropertyChangeEvent*>(e)->propertyName();
      if(key == "discoverFactoryFilter" || key == "discoverEffectFilter")
      {
        const auto value = property("discoverFactoryFilter").toString();
        proxy.factory = uuid(value); proxy.effect = property("discoverEffectFilter").toString();
        if(proxy.factory.isEmpty() && !value.isEmpty()) proxy.factory = value;
        scope.setText(tr("Clear process filter"));
        scope.setToolTip(proxy.effect.isEmpty() ? value : proxy.effect);
        scope.setVisible(!value.isEmpty() || !proxy.effect.isEmpty()); filter();
      }
    }
    return QWidget::event(e);
  }
  int row() const { return proxy.mapToSource(list.currentIndex()).row(); }
  Row* selected() { const int i = row(); return i < 0 ? nullptr : &rows.items[i]; }
  QString packages() const { return activePackages.isEmpty() ? settings.getPackagesPath() : activePackages; }
  void pathsChanged(bool remember = true)
  {
    const auto source = sourcePath.text().trimmed(); const auto path = catalogPath.text().trimmed();
    if((!source.isEmpty() && (!QDir::isAbsolutePath(source) || !QFileInfo(source).isDir()))
       || (!path.isEmpty() && (!QDir::isAbsolutePath(path) || !QFileInfo(path).isFile())))
    {
      status.setText(tr("Choose an existing local catalog file and packages folder. The previous selection is unchanged."));
      catalogPath.setText(activeCatalog); sourcePath.setText(activePackages);
      if(rows.items.empty() && job == Job::Idle) load(false);
      return;
    }
    requestedPackages = source; requestedCatalog = path; load(false, remember);
  }
  void bindDocument(score::Document* d)
  {
    disconnect(selectionConnection);
    if(d) selectionConnection = connect(&d->context().selectionStack, &score::SelectionStack::currentSelectionChanged, this, [this] { targetChanged(); });
    targetChanged();
  }
  Process::ProcessModel* target() const
  {
    if(auto d = ctx.docManager.currentDocument())
    {
      const auto s = d->context().selectionStack.currentSelection();
      if(s.size() == 1) return qobject_cast<Process::ProcessModel*>(s.at(0).data());
    }
    return nullptr;
  }
  void factoryAdded(const score::InterfaceBase& base)
  {
    const auto& f = static_cast<const Process::ProcessModelFactory&>(base);
    const auto id = keyText(f.concreteKey());
    for(int i = 0; i < int(rows.items.size()); ++i)
    {
      auto& r = rows.items[i];
      if(r.factory != id) continue;
      r.factoryLoaded = true;
      if(!r.verified.isEmpty()) r.nativePreset = Process::Preset::fromFile(factories, r.verified);
      rows.changed(i);
    }
    filter();
  }
  void targetChanged()
  {
    ++targetEpoch; proxy.targetFactory.clear(); proxy.targetEffect.clear();
    if(auto* t = target())
    {
      proxy.targetFactory = keyText(t->concreteKey());
      proxy.targetEffect = t->effect();
    }
    if(proxy.availability == Availability::Compatible) filter(); else display();
  }
  void filter()
  {
    proxy.terms = query.text().simplified().toCaseFolded().split(' ', Qt::SkipEmptyParts);
    proxy.kind = kind.currentData().toString(); proxy.mode = mode.currentData().toString(); proxy.input = input.currentData().toString();
    proxy.availability = static_cast<Availability>(availability.currentIndex());
    proxy.knownRights = knownRights.isChecked(); proxy.observed = observed.isChecked(); proxy.maxDownload = maxDownload.currentData().toLongLong();
    const int active = int(!proxy.kind.isEmpty()) + int(!proxy.mode.isEmpty()) + int(!proxy.input.isEmpty())
                     + int(proxy.availability != Availability::All) + int(proxy.knownRights)
                     + int(proxy.observed) + int(proxy.maxDownload >= 0);
    filters.setText(active ? tr("Filters (%1)").arg(active) : tr("Filters"));
    proxy.refresh();
    if(!list.currentIndex().isValid() && proxy.rowCount()) list.setCurrentIndex(proxy.index(0,0));
    count.setText(tr("%1 of %2 catalog items").arg(proxy.rowCount()).arg(rows.items.size()));
    web.setVisible(!proxy.rowCount() && !query.text().trimmed().isEmpty()); display();
  }
  void fillFilters()
  {
    QSet<QString> modes, inputs;
    for(const auto& r : rows.items) { if(!r.mode.isEmpty()) modes.insert(r.mode); if(!r.input.isEmpty()) inputs.insert(r.input); }
    auto fill = [](QComboBox& box, const QSet<QString>& choices, const QString& all) {
      const auto old = box.currentData(); QSignalBlocker guard{box}; box.clear(); box.addItem(all, "");
      auto values = choices.values(); values.sort(Qt::CaseInsensitive);
      for(const auto& s : values) box.addItem(s,s);
      box.setCurrentIndex(std::max(0,box.findData(old)));
    };
    fill(mode, modes, tr("All modes")); fill(input, inputs, tr("Any input"));
  }
  template<typename Work, typename Done>
  void run(Job next, QString message, Work work, Done done)
  {
    stop.request_stop(); stop = std::stop_source{};
    const auto token = stop.get_token(); const auto epoch = ++jobEpoch;
    job = next; status.setText(message); cancel.setEnabled(true); display();
    workers.start([this, token, epoch, work = std::move(work), done = std::move(done)]() mutable {
      auto result = work(token);
      QMetaObject::invokeMethod(this, [this, token, epoch, result = std::move(result), done = std::move(done)]() mutable {
        if(epoch != jobEpoch) return;
        job = Job::Idle; done(std::move(result), token.stop_requested()); display();
      }, Qt::QueuedConnection);
    });
  }
  void load(bool online, bool remember = false)
  {
    const auto root = settings.getRootPath(); const auto path = online ? QString{} : requestedCatalog;
    run(online ? Job::Refresh : Job::Load, online ? tr("Checking signed catalog update…") : tr("Reading offline catalog…"),
        [online, root, path](std::stop_token s) {
      if(online)
      {
        const auto result = CatalogRelease::refresh(root,s);
        if(!result.error.isEmpty()) { CatalogFile c; c.error = result.error; return c; }
        auto file = readCatalog(result.path, root, s);
        file.source = tr("Signed offline catalog");
        return file;
      }
      return readCatalog(path,root,s);
    }, [this, path, remember](CatalogFile result, bool cancelled) {
      if(cancelled || !result.error.isEmpty())
      {
        status.setText(cancelled ? tr("Catalog load cancelled.") : result.error);
        catalogPath.setText(activeCatalog); requestedCatalog = activeCatalog;
        sourcePath.setText(activePackages); requestedPackages = activePackages;
        if(!cancelled && rows.items.empty() && !path.isEmpty())
        {
          fallbackReason = tr("Could not load the trusted file: %1").arg(result.error);
          requestedCatalog.clear();
          load(false);
        }
        return;
      }
      QHash<QString, bool> available;
      for(auto& r : result.rows) if(!r.factory.isEmpty())
      {
        auto it = available.constFind(r.factory);
        if(it == available.cend())
          it = available.insert(r.factory, factories.get(UuidKey<Process::ProcessModel>::fromString(r.factory)) != nullptr);
        r.factoryLoaded = it.value();
      }
      activeCatalog = requestedCatalog = path; catalogPath.setText(path);
      activePackages = requestedPackages;
      catalogSource = std::move(result.source);
      if(remember)
      {
        QSettings{}.setValue(localCatalogKey,path);
        QSettings{}.setValue(packageSourceKey,activePackages);
      }
      rows.replace(std::move(result.rows)); fillFilters(); filter();
      const QString warning = std::exchange(fallbackReason,{}) + '\n' + result.recoveryError;
      status.setText(warning.trimmed());
    });
  }
  QString mediaPath()
  {
    auto* r = selected();
    if(!r || r->verified.isEmpty() || r->samplePath.isEmpty()) return {};
    const auto dir = QFileInfo(r->verified).canonicalFilePath();
    const QFileInfo f{r->external ? QDir(settings.getPackagesPath()).filePath(r->sampleSource)
                                 : QDir(r->verified).filePath(r->samplePath)};
    const auto p = f.canonicalFilePath();
    return !dir.isEmpty() && f.isFile() && p.startsWith(dir + '/') ? p : QString{};
  }
  void display();
  void renderReport();
  void start(Job, int sourceRow = -1, Process::FileDropReady ready = {});
  void confirmPresetDrop(int sourceRow, Process::FileDropReady ready);

  const score::GUIApplicationContext& ctx;
  Settings::Model& settings;
  const Process::ProcessFactoryList& factories;
  QThreadPool workers;
  std::stop_source stop;
  Job job{};
  quint64 jobEpoch{}, selectionEpoch{}, targetEpoch{};
  quint64 rowEpoch{}, renderedEpoch{};
  int renderedRow{-2};
  QMetaObject::Connection selectionConnection;
  QString activeCatalog, requestedCatalog, activePackages, requestedPackages, catalogSource, refreshReason, fallbackReason;
  Rows rows; Filter proxy;
  QWidget options;
  QDialog sources{this}, inspector{this};
  QToolButton filters, primary, moreActions, inspect;
  QMenu menu{this};
  QLineEdit query, catalogPath, sourcePath;
  QComboBox kind, availability, mode, input, maxDownload;
  QCheckBox knownRights, observed;
  QLabel count, status, title, facts, hint;
  QTableView list; QPlainTextEdit details;
  QPushButton files, scope, cancel, refresh, web;
  QAction estimate{this}, install{this}, verify{this}, external{this}, repair{this}, remove{this}, apply{this}, media{this}, reveal{this};
};

void Browser::display()
{
  const bool idle = job == Job::Idle;
  auto* r = selected();
  const bool preset = r && r->kind == "preset";
  const bool dataset = r && r->kind == "dataset";
  const bool actionable = r && !r->blocked;
  const bool ready = actionable && !r->verified.isEmpty();
  rows.allowDrag = idle;
  files.setEnabled(r && r->memberCount > 0);
  inspect.setEnabled(r != nullptr);
  options.setEnabled(idle); sources.setEnabled(idle); refresh.setEnabled(refreshReason.isEmpty() && activeCatalog.isEmpty());
  estimate.setVisible(actionable); estimate.setEnabled(idle && actionable);
  install.setVisible(actionable && (!r->current || r->damaged)); install.setEnabled(idle && actionable && r->plan && r->plan->error.isEmpty() && (!r->current || r->damaged));
  install.setText(dataset ? tr("Install dataset") : (r && r->owned ? tr("Install revision") : tr("Install preset")));
  install.setToolTip(tr("Check install size first to review transfer and disk space."));
  verify.setVisible(r && r->owned && !r->blocked); verify.setEnabled(idle);
  repair.setVisible(r && r->owned && !r->blocked); repair.setEnabled(idle);
  repair.setText(r && r->repairPlan && r->repairPlan->error.isEmpty() ? tr("Repair files") : tr("Check repair size"));
  remove.setVisible(r && r->owned); remove.setEnabled(idle);
  external.setVisible(actionable); external.setEnabled(idle);
  external.setToolTip(tr("Verify the original files in the active library's packages folder. Nothing is copied."));
  reveal.setVisible(ready); reveal.setEnabled(idle && ready);
  media.setVisible(dataset && ready && !r->samplePath.isEmpty()); media.setEnabled(idle && dataset && ready && !r->samplePath.isEmpty());
  apply.setVisible(preset && ready && r->nativePreset);
  const auto* t = preset && ready ? target() : nullptr;
  apply.setEnabled(idle && ready && r->nativePreset && t && t->presetMatches(*r->nativePreset));
  cancel.setVisible(!idle && job != Job::Remove);
  QAction* next{};
  if(actionable)
  {
    if(r->reviewingRepair && r->repairPlan && r->repairPlan->error.isEmpty()) next = &repair;
    else if(!r->reviewingRepair && install.isEnabled()) next = &install;
    else if(r->damaged) next = &repair;
    else if(r->current && !ready) next = &verify;
    else if(ready) next = apply.isEnabled() ? &apply : media.isVisible() ? &media : &reveal;
    else next = &estimate;
  }
  if(auto* previous = primary.defaultAction(); previous != next)
  {
    if(previous) { primary.removeAction(previous); menu.addAction(previous); }
    if(next) menu.removeAction(next);
    primary.setDefaultAction(next);
  }
  primary.setVisible(next != nullptr);
  bool hasOtherActions{};
  for(const auto* a : menu.actions()) hasOtherActions |= a->isVisible();
  moreActions.setVisible(hasOtherActions);
  moreActions.setEnabled(idle);
  const auto currentRow = row();
  if(currentRow == renderedRow && rowEpoch == renderedEpoch) return;
  renderedRow = currentRow;
  renderedEpoch = rowEpoch;
  title.setText(r ? r->name : tr("No matching items"));
  facts.setVisible(r != nullptr);
  if(!r)
  {
    hint.setText(tr("Try another search or change the filters."));
    hint.show();
    if(inspector.isVisible()) renderReport();
    return;
  }
  const auto runtime = dataset ? tr("No plug-in needed") : !preset ? tr("No compatible process")
      : r->factoryLoaded ? tr("Plug-in available") : tr("Missing process plug-in");
  const auto state = r->blocked ? tr("Unavailable") : r->damaged ? tr("Needs repair")
      : ready ? (r->external ? tr("Verified external pack") : tr("Verified managed files"))
      : r->current ? tr("Installed, not verified") : r->owned ? tr("Different revision or missing files") : tr("Not installed");
  const auto size = r->memberCount && r->logicalBytes >= 0 ? sizeText(r->logicalBytes) : tr("Size unknown");
  facts.setText(tr("%1: %2\n%3. %4.\n%5. %6.").arg(r->kind, r->pack, state, runtime, size,
      r->licenseKnown ? tr("License recorded") : tr("License not confirmed")));
  const auto& plan = r->reviewingRepair ? r->repairPlan : r->plan;
  hint.setText(plan && plan->error.isEmpty()
      ? tr("Download: %1. Extra disk space: %2.").arg(sizeText(plan->networkBytes), sizeText(plan->peakBytes))
      : ready && r->usable() ? (dataset ? tr("Drag this folder to use the dataset.") : tr("Drag this preset into the score."))
      : r->canPreparePreset() ? tr("Drag into the score or check the install size.")
      : r->blocked ? tr("See Details for requirements and restrictions.") : QString{});
  hint.setVisible(!hint.text().isEmpty());
  if(inspector.isVisible()) renderReport();
}

void Browser::renderReport()
{
  const auto* r = selected();
  inspector.setWindowTitle(r ? tr("Details: %1").arg(r->name) : tr("Item details"));
  if(!r) { details.clear(); return; }
  const bool dataset = r->kind == "dataset", preset = r->kind == "preset";
  const bool actionable = !r->blocked, ready = actionable && !r->verified.isEmpty();
  const auto& o = r->item;
  QStringList lines{r->name};
  auto field = [&](QString title, const QString& value) { if(!value.isEmpty()) lines << title + ": " + value; };
  field(tr("Kind"), r->kind); field(tr("Package"), r->pack); field(tr("Category"), words(o.value("category")));
  field(tr("Catalog"), catalogSource);
  field(tr("Outcome"), words(o.value("outcome"))); if(auto d = words(o.value("description")); !d.isEmpty()) lines << d;
  field(tr("Data"), r->damaged ? tr("Needs repair") : ready ? (r->external ? tr("Verified external pack") : tr("Verified managed files"))
       : r->current ? tr("Installed; verify before use") : r->owned ? tr("Owned; different revision or missing publication") : tr("Not managed"));
  field(tr("Runtime"), dataset ? tr("Dataset; no process required") : !preset ? tr("No qualified process")
       : r->factoryLoaded ? tr("Plug-in available. Engine and device not tested here.") : tr("Missing process plug-in. Install the required add-on to use this preset."));
  for(const auto& e : o.value("testEvidence").toArray())
  {
    const auto test = e.toObject();
    for(auto [key,title] : {std::pair{"scope",tr("Test scope")}, {"device",tr("Test device")},
                           {"runtime",tr("Test runtime")}, {"input",tr("Test input")}, {"expected",tr("Expected")}, {"result",tr("Observed")}})
      field(title,words(test.value(key)));
  }
  field(tr("Evidence"), words(o.value("evidence")).isEmpty() ? tr("Inventory only; no observed output recorded") : words(o.value("evidence")));
  lines << tr("No catalog preview. Selecting an item does not run it.");
  for(auto [k,title] : {std::pair{"input",tr("Connect")}, {"output",tr("Result")}, {"mode",tr("Mode")}, {"language",tr("Language")},
                         {"requirements",tr("Requires")}, {"blockers",tr("Blocked")}, {"rights",tr("Rights")}, {"attribution",tr("Attribution")},
                         {"collection",tr("Collection")}, {"split",tr("Split")}, {"labels",tr("Labels")}, {"format",tr("Format")}, {"variants",tr("Variants")}, {"tags",tr("Keywords")}})
    field(title,words(o.value(k)));
  const auto data = o.value("dataset").toObject();
  for(auto [key,title] : {std::pair{"collection",tr("Collection")}, {"release",tr("Release")}, {"split",tr("Split")},
                         {"modality",tr("Modality")}, {"language",tr("Language")}, {"format",tr("Format")},
                         {"schema",tr("Columns")}, {"labels",tr("Labels")}, {"clips",tr("Clips")}, {"recordings",tr("Recordings")}})
    field(title,words(data.value(key)));
  field(tr("Provenance"),words(o.value("provenanceNote")));
  field(tr("Process"), r->factory + (r->effect.isEmpty() ? QString{} : " / " + r->effect));
  field(tr("Revision"), words(o.value("revision"))); field(tr("Source preset"),words(o.value("presetPath")));
  field(tr("Manifest"), r->memberCount == 0 || r->logicalBytes < 0
      ? tr("No complete byte estimate recorded")
      : tr("%1 file(s), %2 declared").arg(r->memberCount).arg(sizeText(r->logicalBytes)));
  if(r->plan && r->plan->error.isEmpty())
    field(tr("Install estimate"), tr("%1 download, %2 cached, %3 additional disk space").arg(sizeText(r->plan->networkBytes),sizeText(r->plan->cachedBytes),sizeText(r->plan->peakBytes)));
  else if(actionable) field(tr("Transfer"), tr("Check install size for download and cache reuse"));
  if(r->repairPlan && r->repairPlan->error.isEmpty())
    field(tr("Repair estimate"), tr("%1 download, %2 cached, %3 additional disk space").arg(sizeText(r->repairPlan->networkBytes),sizeText(r->repairPlan->cachedBytes),sizeText(r->repairPlan->peakBytes)));
  field(tr("Library"),settings.getRootPath()); field(tr("Import from"),packages()); field(tr("Verified path"),r->verified);
  if(ready && r->usable()) lines << (dataset ? tr("Drag the verified dataset folder or reveal its contents.") : tr("Drag the verified .scp into a scenario, or select a matching process and apply."));
  else if(r->canPreparePreset())
    lines << tr("Drag this preset into the score. If installation is needed, review the size before any files are acquired.");
  details.setPlainText(lines.join('\n'));
}

void Browser::confirmPresetDrop(int sourceRow, Process::FileDropReady ready)
{
  const auto& r = rows.items[sourceRow];
  const auto& plan = *r.plan;
  auto* box = new QMessageBox{QMessageBox::Question, tr("Install dropped preset?"),
      tr("Install %1 and add it where you dropped it?\n\nDownload: %2\nAdditional disk space: %3")
          .arg(r.name, sizeText(plan.networkBytes), sizeText(plan.peakBytes)),
      QMessageBox::Yes | QMessageBox::Cancel, this};
  box->setTextFormat(Qt::PlainText);
  box->setDefaultButton(QMessageBox::Cancel);
  box->setAttribute(Qt::WA_DeleteOnClose);
  const QPersistentModelIndex item = rows.index(sourceRow, Rows::Name);
  connect(box, &QDialog::finished, this,
      [this, item, epoch = jobEpoch, ready = std::move(ready)](int answer) mutable {
        if(!item.isValid() || epoch != jobEpoch) return;
        if(answer == QMessageBox::Yes)
          start(Job::Install, item.row(), std::move(ready));
        else
          status.setText(tr("Drop cancelled. No preset installed."));
      });
  box->open();
}

void Browser::start(Job action, int sourceRow, Process::FileDropReady ready)
{
  const int index = sourceRow < 0 ? row() : sourceRow;
  auto* r = index < 0 || index >= int(rows.items.size()) ? nullptr : &rows.items[index];
  if(job != Job::Idle || !r || (r->blocked && action != Job::Remove)) return;
  const auto root = settings.getRootPath(), source = packages(), pack = settings.getPackagesPath();
  const bool useExternal = r->external;
  const auto id = r->id;
  const auto guardedTarget = QPointer<Process::ProcessModel>{target()};
  const auto guardedDoc = QPointer<score::Document>{ctx.docManager.currentDocument()};
  const auto guardT = targetEpoch, guardS = selectionEpoch;
  if(action == Job::Apply && (!guardedTarget || !guardedDoc || !r->usable() || r->verified.isEmpty())) return;
  if(action == Job::Estimate || action == Job::EstimateRepair)
  {
    run(action, tr("Checking source, cache and disk space for %1…").arg(r->name), [item=r->item,source,root,action](std::stop_token s) {
      return action == Job::Estimate ? ModelStore::plan(item,source,root,s) : ModelStore::repairPlan(item,source,root,s);
    }, [this,index,action,ready = std::move(ready)](ModelStore::Plan p,bool cancelled) mutable {
      status.setText(cancelled ? tr("Size check cancelled.") : p.error.isEmpty() ? tr("Review the transfer and disk estimate before continuing.") : p.error);
      if(!cancelled)
      {
        rows.items[index].reviewingRepair = action == Job::EstimateRepair;
        (action == Job::Estimate ? rows.items[index].plan : rows.items[index].repairPlan) = std::move(p);
        rows.changed(index); filter();
        if(ready && rows.items[index].plan && rows.items[index].plan->error.isEmpty())
          confirmPresetDrop(index, std::move(ready));
      }
    }); return;
  }
  qint64 networkBudget{};
  if(action == Job::Install || action == Job::Repair)
  {
    const auto& plan = action == Job::Install ? r->plan : r->repairPlan;
    if(!plan || !plan->error.isEmpty()) return;
    networkBudget = plan->networkBytes;
  }
  QString message;
  switch(action)
  {
    case Job::Install: message = tr("Installing"); break;
    case Job::Repair: message = tr("Repairing"); break;
    case Job::Remove: message = tr("Removing"); break;
    default: message = tr("Verifying files for"); break;
  }
  run(action, message + ' ' + r->name + "…", [item=r->item,action,root,source,pack,useExternal,networkBudget](std::stop_token s) {
    switch(action)
    {
      case Job::Install: return ModelStore::install(item,source,root,s,networkBudget);
      case Job::Repair: return ModelStore::repair(item,source,root,s,networkBudget);
      case Job::Remove: return ModelStore::remove(item,root);
      case Job::External: return ModelStore::existing(item,pack,s);
      case Job::Apply: if(useExternal) return ModelStore::existing(item,pack,s); [[fallthrough]];
      default: return ModelStore::verify(item,root,s);
    }
  }, [this,index,id,action,root,useExternal,guardedTarget,guardedDoc,guardT,guardS,ready = std::move(ready)](ModelStore::Result result,bool cancelled) {
    auto& entry = rows.items[index];
    entry.owned = ModelStore::hasReceipt(entry.item,root);
    entry.current = entry.owned && !ModelStore::installedPath(entry.item,root).isEmpty();
    const bool externalPath = action == Job::External || (action == Job::Apply && useExternal);
    const bool published = action == Job::Install || action == Job::Repair || action == Job::Remove;
    if(published)
    {
      entry.plan.reset();
      entry.repairPlan.reset();
      entry.reviewingRepair = false;
    }
    if(cancelled && !published)
    {
      status.setText(tr("Operation cancelled."));
      return;
    }
    if(!result.error.isEmpty())
    {
      if(!cancelled && (!externalPath || entry.external))
      {
        entry.verified.clear(); entry.damaged = !externalPath && entry.owned && (action == Job::Verify || action == Job::Apply || action == Job::Repair);
      }
      status.setText(cancelled ? tr("Operation cancelled.") : result.error);
    }
    else if(action == Job::Remove)
    {
      entry.verified.clear(); entry.external = entry.damaged = false; entry.plan.reset(); status.setText(tr("Managed publication removed."));
    }
    else
    {
      entry.verified = externalPath || entry.current ? result.path : QString{};
      entry.external = externalPath; entry.damaged = false;
      if(!entry.verified.isEmpty())
      {
        const QFileInfo f{entry.verified};
        entry.verifiedSize = f.size();
        entry.verifiedMtime = f.lastModified().toMSecsSinceEpoch();
      }
      entry.nativePreset = entry.kind == "preset" && entry.factoryLoaded && !entry.verified.isEmpty()
          ? Process::Preset::fromFile(factories,entry.verified) : nullptr;
      if(action == Job::Apply)
      {
        if(cancelled || guardT != targetEpoch || guardS != selectionEpoch || !guardedDoc || !guardedTarget
           || guardedDoc != ctx.docManager.currentDocument() || guardedTarget != target() || row() != index || entry.id != id)
          status.setText(tr("Target or selection changed; no preset applied."));
        else if(const auto& p = entry.nativePreset;
                p && guardedTarget->presetMatches(*p) && Process::loadPreset(*guardedTarget,*p,guardedDoc->context()))
          status.setText(tr("Applied to the selected process (one undo step)."));
        else status.setText(tr("The selected process cannot load this preset."));
      }
      else status.setText(entry.verified.isEmpty() ? tr("Installed revision differs from this catalog entry. Check the size to install the current revision.")
          : tr("Files verified."));
    }
    rows.changed(index); filter();
    if(ready && !cancelled && result.error.isEmpty() && entry.usable() && !entry.verified.isEmpty())
      ready(entry.verified);
  });
}
}

QWidget* makeModelBrowser(const score::GUIApplicationContext& ctx, QWidget* parent)
{
  return new Browser{ctx,parent};
}
}
