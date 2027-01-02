#include "ProcessWidget.hpp"

#include <Process/ApplicationPlugin.hpp>
#include <Process/PresetTree.hpp>
#include <Process/Process.hpp>
#include <Process/PreviewSettings.hpp>
#include <Process/ProcessList.hpp>

#include <Library/Snippet.hpp>
#include <Library/PresetFile.hpp>
#include <Library/PresetSaving.hpp>
#include <Library/ItemModelFilterLineEdit.hpp>
#include <Library/LibrarySettings.hpp>
#include <Library/LibraryWidget.hpp>
#include <Library/PresetItemModel.hpp>
#include <Library/ProcessesItemModel.hpp>
#include <Library/RecursiveFilterProxy.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/widgets/Pixmap.hpp>
#include <score/tools/File.hpp>
#include <score/tools/ProjectFiles.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/MarginLess.hpp>
#include <score/widgets/MessageBox.hpp>

#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>
#include <core/view/FixedTabWidget.hpp>
#include <core/view/Window.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>

#include <QApplication>
#include <QLabel>
#include <QFile>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QMainWindow>
#include <QScrollArea>
#include <QTimer>
#include <QPushButton>
#include <QSettings>
#include <QShortcut>
#include <QSortFilterProxyModel>
#include <QToolButton>
#include <QVBoxLayout>

namespace Library
{
class InfoWidget final : public QScrollArea
{
public:
  InfoWidget(QWidget* parent)
      : QScrollArea{parent}
  {
    setObjectName(QStringLiteral("ProcessInfo"));
    // A long description scrolls rather than taking the presets' room
    setWidgetResizable(true);
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setMaximumHeight(160);
    // As tall as its text: the room left goes to the description being edited
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    auto content = new QWidget;
    auto lay = new score::MarginLess<QVBoxLayout>{content};
    lay->setAlignment(Qt::AlignTop);
    lay->setContentsMargins(6, 6, 6, 6);
    QFont f;
    f.setBold(true);
    m_name.setFont(f);
    m_name.setAlignment(Qt::AlignTop);
    lay->addWidget(&m_name);
    lay->addWidget(&m_author);
    m_author.setWordWrap(true);
    m_author.setAlignment(Qt::AlignTop);
    lay->addWidget(&m_io);
    lay->addWidget(&m_description);
    m_description.setWordWrap(true);
    m_description.setAlignment(Qt::AlignTop);
    lay->addWidget(&m_tags);
    m_tags.setWordWrap(true);
    m_tags.setAlignment(Qt::AlignTop);
    m_documentationLink.setAlignment(Qt::AlignBottom);
    lay->addStretch(2);
    lay->addWidget(&m_documentationLink);
    setWidget(content);
    setVisible(false);
  }

  //! As tall as its text, up to its maximum, past which it scrolls
  QSize sizeHint() const override
  {
    int h = 0;
    if(auto w = widget())
    {
      // Wrapped text is as tall as the width it wraps in
      const int width = viewport()->width();
      h = w->hasHeightForWidth() && width > 0 ? w->heightForWidth(width)
                                               : w->sizeHint().height();
      h += 2 * frameWidth();
    }
    return {QScrollArea::sizeHint().width(), std::min(h, maximumHeight())};
  }

  //! A scroll area is otherwise never shorter than about four lines, however
  //! little text it holds
  QSize minimumSizeHint() const override
  {
    return {QScrollArea::minimumSizeHint().width(), std::min(sizeHint().height(), 40)};
  }

  //! `snippet`: what the snippet `d` says of itself, if it is one
  void setData(const std::optional<ProcessData>& d, const SnippetInfo* snippet = nullptr)
  {
    setContent(d, snippet);
    updateVisibility();
  }

  //! The description of what is shown, hidden while an editable one is
  void showDescription(bool on)
  {
    m_showDescription = on;
    updateVisibility();
  }

private:
  //! Empty lines take no room
  void updateVisibility()
  {
    for(QLabel* l : {&m_author, &m_io, &m_tags, &m_documentationLink})
      l->setVisible(!l->text().isEmpty());
    m_description.setVisible(m_showDescription && !m_description.text().isEmpty());
    updateGeometry();
  }

  void setContent(const std::optional<ProcessData>& d, const SnippetInfo* snippet)
  {
    m_author.setText(QString{});
    m_description.setText(QString{});
    m_io.setText(QString{});
    m_tags.setText(QString{});
    m_documentationLink.clear();

    if(d && d->key == snippetKey())
    {
      setVisible(true);
      m_name.setText(d->prettyName);
      if(snippet)
      {
        // Hidden while the field below edits it
        m_description.setText(snippet->description);
        if(!snippet->tags.isEmpty())
          m_tags.setText(tr("Tags: ") + snippet->tags.join(", "));
      }
      return;
    }

    if(d)
    {
      if(auto f
         = score::GUIAppContext().interfaces<Process::ProcessFactoryList>().get(d->key))
      {
        setVisible(true);
        auto desc = f->descriptor(d->customData);

        if(!d->prettyName.isEmpty())
          m_name.setText(d->prettyName);
        else
          m_name.setText(desc.prettyName);

        if(!desc.author.isEmpty())
          m_author.setText(tr("Provided by ") + desc.author);
        else
          m_author.setText(tr("Author unknown"));

        if(!desc.description.isEmpty())
          m_description.setText(desc.description);

        // Those without any get them with what is put in them
        const bool ins = desc.inlets && !desc.inlets->empty();
        const bool outs = desc.outlets && !desc.outlets->empty();
        QString io;
        if(ins)
        {
          io += QString::number(desc.inlets->size()) + tr(" input");
          if(desc.inlets->size() > 1)
            io += "s";
        }
        if(ins && outs)
          io += ", ";
        if(outs)
        {
          io += QString::number(desc.outlets->size()) + tr(" output");
          if(desc.outlets->size() > 1)
            io += "s";
        }
        m_io.setText(io);
        if(!desc.tags.empty())
        {
          m_tags.setText(tr("Tags: ") + desc.tags.join(", "));
        }

        if(!desc.documentationLink.isEmpty())
        {
          QString linkText = "Explore the documentation";
          QString iconPath = ":/icons/undock_on.png";
          QString iconHtml = "<img src=\"" + iconPath + "\" width=\"16\" height=\"16\" style=\"vertical-align:middle;\" />";
          QString fullLink = "<a href=\"" + desc.documentationLink.toString() + "\">" + linkText + " " + iconHtml + "</a>";
          m_documentationLink.setTextFormat(Qt::RichText);
          m_documentationLink.setText(fullLink);
          m_documentationLink.setOpenExternalLinks(true);
        }

        return;
      }
    }

    setVisible(false);
  }

  QLabel m_name;
  QLabel m_io;
  QLabel m_description;
  QLabel m_author;
  QLabel m_tags;
  QLabel m_documentationLink;
  bool m_showDescription{true};
};

//! Calls `done` when it loses the focus: where an edit is finished.
class DescriptionEdit final : public QPlainTextEdit
{
public:
  DescriptionEdit(std::function<void()> done, QWidget* parent)
      : QPlainTextEdit{parent}
      , m_done{std::move(done)}
  {
    setTabChangesFocus(true);
  }

private:
  void focusOutEvent(QFocusEvent* e) override
  {
    QPlainTextEdit::focusOutEvent(e);
    m_done();
  }
  std::function<void()> m_done;
};

ProcessWidget::ProcessWidget(const score::GUIApplicationContext& ctx, QWidget* parent)
    : QWidget{parent}
    , m_processModel{new ProcessesItemModel{ctx, this}}
    , m_presetModel{new PresetItemModel{ctx, this}}
    , m_preview{this}
{
  auto slay = new score::MarginLess<QVBoxLayout>{this};
  setLayout(slay);

  setStatusTip(
      QObject::tr("This panel shows the available processes.\n"
                  "They can be drag'n'dropped in the score, in intervals, "
                  "and sometimes in effect chains."));

  {
    m_notice.setWordWrap(true);
    m_notice.setTextFormat(Qt::RichText);
    m_notice.setTextInteractionFlags(Qt::TextBrowserInteraction);
    m_notice.setOpenExternalLinks(false);
    m_notice.setContentsMargins(4, 4, 4, 4);
    m_notice.hide();
    slay->addWidget(&m_notice);
    connect(&m_notice, &QLabel::linkActivated, this, [this](const QString&) {
      if(m_noticeAction)
        m_noticeAction();
    });
  }

  QLineEdit* filter{};

  {
    auto processFilterProxy = new ProcessFilterProxy{this};
    processFilterProxy->setSourceModel(m_processModel);
    processFilterProxy->setFilterKeyColumn(0);
    filter = new ItemModelFilterLineEdit{*processFilterProxy, m_tv, this};
    m_processFilter = filter;
    slay->addWidget(filter);
    slay->addWidget(&m_tv, 3);
    m_tv.setModel(processFilterProxy);
    // Only snippets can be edited, by their name: F2 or their menu
    m_tv.setEditTriggers(QAbstractItemView::EditKeyPressed);
    // A renamed snippet is another file: what shows it is built again
    connect(
        m_processModel, &QAbstractItemModel::dataChanged, this,
        [this, processFilterProxy](const QModelIndex& first, const QModelIndex&) {
      if(m_tv.selectionModel()
         && m_tv.selectionModel()->isSelected(processFilterProxy->mapFromSource(first)))
        m_tv.reselect();
    });
    m_tv.setStatusTip(statusTip());
    m_tv.setUniformRowHeights(true);
    setup_treeview(m_tv);
  }

  {
    auto lay = new score::MarginLess<QHBoxLayout>{&m_targetBar};
    lay->setContentsMargins(4, 2, 2, 2);
    m_targetLabel.setTextFormat(Qt::PlainText);
    // A browser's preview toggle: lit while presets load as they are browsed
    auto audition = new QPushButton{&m_targetBar};
    audition->setCheckable(true);
    audition->setFlat(true);
    audition->setMinimumWidth(24);
    audition->setMaximumWidth(24);
    const auto onIcon = QIcon{score::get_pixmap(":/icons/headphones_on.png")};
    const auto offIcon = QIcon{score::get_pixmap(":/icons/headphones_off.png")};
    const auto showAudition = [=, this](bool on) {
      audition->setIcon(on ? onIcon : offIcon);
      audition->setToolTip(
          on ? tr("Presets load as you move through them. Click to only load "
                  "one on Enter or a double-click.")
             : tr("Presets load on Enter or a double-click. Click to load them "
                  "as you move through them."));
    };
    m_auditionEnabled = QSettings{}.value("Library/AuditionPresets", true).toBool();
    audition->setChecked(m_auditionEnabled);
    showAudition(m_auditionEnabled);
    connect(audition, &QPushButton::toggled, this, [this, showAudition](bool on) {
      m_auditionEnabled = on;
      QSettings{}.setValue("Library/AuditionPresets", on);
      showAudition(on);
      // What is heard is kept
      m_audition.commit();
      m_presetModel->refreshCurrent();
    });
    lay->addWidget(audition);
    lay->addWidget(&m_targetLabel, 1);
    auto save = new QToolButton{&m_targetBar};
    save->setText(tr("Save"));
    save->setToolTip(
        tr("Save the process's current state as a preset, in the selected folder"));
    connect(save, &QToolButton::clicked, this, [this] {
      if(auto proc = m_presetModel->target())
        m_presetModel->savePreset(
            *proc, m_presetModel->folderPath(m_presets.currentIndex()).join('/'));
    });
    lay->addWidget(save);
    auto close = new QToolButton{&m_targetBar};
    close->setIcon(QIcon{score::get_pixmap(":/icons/close_off.png")});
    close->setAutoRaise(true);
    close->setToolTip(tr("Stop loading the presets into this process"));
    connect(close, &QToolButton::clicked, this, &ProcessWidget::clearTarget);
    lay->addWidget(close);
    m_targetBar.hide();
    slay->addWidget(&m_targetBar);
  }

  {
    auto search = new QLineEdit{this};
    m_presetSearch = search;
    search->setPlaceholderText(tr("Search presets"));
    // Typed in, the list is still browsed with the arrows, Return loads the
    // preset and Escape cancels what is being auditioned, as from the list
    struct ToList final : QObject
    {
      QWidget* list{};
      using QObject::QObject;
      bool eventFilter(QObject*, QEvent* ev) override
      {
        if(ev->type() != QEvent::KeyPress)
          return false;
        switch(static_cast<QKeyEvent*>(ev)->key())
        {
          case Qt::Key_Up:
          case Qt::Key_Down:
          case Qt::Key_PageUp:
          case Qt::Key_PageDown:
          case Qt::Key_Return:
          case Qt::Key_Enter:
          case Qt::Key_Escape:
            QCoreApplication::sendEvent(list, ev);
            return true;
          default:
            return false;
        }
      }
    };
    auto forward = new ToList{search};
    forward->list = &m_presets;
    search->installEventFilter(forward);
    search->setClearButtonEnabled(true);
    connect(search, &QLineEdit::textChanged, m_presetModel, &PresetItemModel::setFilterText);
    slay->addWidget(search);
    m_presets.setPresetModel(m_presetModel);
    slay->addWidget(&m_presets, 2);

    connect(search, &QLineEdit::textChanged, this, [this] { updatePresetsSize(); });
    const auto resize = [this] { updatePresetsSize(); };
    connect(m_presetModel, &QAbstractItemModel::modelReset, this, resize);
    connect(m_presetModel, &QAbstractItemModel::layoutChanged, this, resize);
    connect(m_presetModel, &QAbstractItemModel::rowsInserted, this, resize);
    connect(m_presetModel, &QAbstractItemModel::rowsRemoved, this, resize);
  }

  slay->addWidget(&m_preview);
  {
    auto previewLay = new score::MarginLess<QHBoxLayout>{&m_preview};
    m_preview.setLayout(previewLay);
    m_preview.hide();
  }

  // Turning previews off has to reach the thumbnail already on screen, not wait
  // for the next selection. Both handlers share m_previewChild, so rebuild the
  // one that is actually showing: re-announcing the tree selection would
  // destroy a preset preview and clear state nothing asked to clear.
  con(Process::PreviewSettings::instance(), &Process::PreviewSettings::enabledChanged,
      this, [this](bool) {
    if(m_presetModel->preset(m_presets.currentIndex()) && m_refreshPresetPreview)
      m_refreshPresetPreview();
    else if(auto* sm = m_tv.selectionModel(); sm && !sm->selectedIndexes().isEmpty())
      m_tv.reselect();
  });

  auto infoWidg = m_info = new InfoWidget{this};
  score::setHelp(infoWidg, statusTip());
  slay->addWidget(infoWidg);

  {
    m_descriptionEdit = new DescriptionEdit{[this] { commitDescription(); }, this};
    m_descriptionEdit->setPlaceholderText(tr("Description"));
    m_descriptionEdit->setToolTip(tr("Saved in the file when the field loses the focus"));
    m_descriptionEdit->setMinimumHeight(60);
    m_descriptionEdit->hide();
    slay->addWidget(m_descriptionEdit, 1);
  }

  connect(
      &m_tv, &ProcessTreeView::selected, this,
      [this, infoWidg, filter](const std::optional<Library::ProcessData>& selected) {
    // Folders (categories, preset and file groups) carry the nil key: they are
    // no process. A factory registered under that key, such as an addon whose
    // uuid is still the template's placeholder, must not stand in for them.
    const auto pdata = selected && selected->key != Process::ProcessModelFactory::ConcreteKey{}
                           ? selected
                           : std::nullopt;
#if defined(_WIN32)
    const bool filter_had_focus = filter->hasFocus();
    const bool tree_had_focus = m_tv.hasFocus();
#endif
    m_preview.hide();

    // A folder or a snippet has no presets: no list nor search for them.
    const bool snippet = pdata && pdata->key == snippetKey();
    const bool hasPresets = pdata && !snippet;
    m_presetsApply = hasPresets;
    m_presets.setVisible(hasPresets);
    updatePresetsSize();

    // What a snippet says of itself, read once for all that shows it
    std::optional<SnippetInfo> snippetInfo;
    if(snippet)
      snippetInfo = readSnippetInfoFile(pdata->customData, false);
    infoWidg->setData(pdata, snippetInfo ? &*snippetInfo : nullptr);

    // Only the user's own snippets are written to
    if(snippet && isUserLibraryFile(pdata->customData))
    {
      editDescription(
          snippetInfo->description,
          [this, path = pdata->customData, tags = snippetInfo->tags](const QString& text) {
        if(!writeSnippetDescription(path, text))
        {
          score::warning(
              this, tr("Snippet"), tr("The description could not be saved in %1").arg(path));
          return;
        }
        m_processModel->setSearchText(
            snippetKey(), path, snippetSearchText(SnippetInfo{text, tags, {}}));
      });
    }
    else
    {
      editDescription({}, {});
    }

    // Another process chosen by the user: its presets no longer load into
    // the one whose button opened them
    if(!m_choosingTarget)
      if(auto t = m_presetModel->target(); t && (!pdata || pdata->key != t->concreteKey()))
        clearTarget();

    // Its presets
    if(pdata)
      m_presetModel->setProcess(Process::ProcessIdentifier{pdata->key, pdata->customData});
    else
      m_presetModel->setProcess(std::nullopt);

    // Update the preview
    delete m_previewChild;
    m_previewChild = nullptr;
    if(pdata)
    {
      if(QFile::exists(pdata->customData))
      {
        for(auto lib : libraryInterface(pdata->customData))
        {
          if((m_previewChild = lib->previewWidget(pdata->customData, &m_preview)))
          {
            m_preview.layout()->addWidget(m_previewChild);
            m_preview.show();
            break;
          }
        }
      }
    }

#if defined(_WIN32)
    for(int i = 0; i < 100; i++)
    {
      QTimer::singleShot(i, this, [=, this] {
        if(filter_had_focus)
          filter->setFocus();
        else if(tree_had_focus)
          m_tv.setFocus();
      });
    }
#endif
  });

  connect(
      &m_presets, &PresetTreeView::selected, this,
      [this, filter](const std::optional<Process::Preset>& selected) {
    if(!selected)
      return;

    // Heard at once in the process the presets load into
    if(auto proc = m_presetModel->target(); proc && m_auditionEnabled)
      if(m_audition.preview(*proc, *selected))
        m_presetModel->refreshCurrent();

#if defined(_WIN32)
    const bool filter_had_focus = filter->hasFocus();
    const bool tree_had_focus = m_tv.hasFocus();
#endif

    m_preview.hide();
    delete m_previewChild;
    m_previewChild = nullptr;

    const auto& preset = *selected;

    // Only the user's own presets are written to
    if(const int row = m_presetModel->presetRow(m_presets.currentIndex());
       m_presetModel->canEdit(row))
      editDescription(
          preset.description, [this, path = preset.path](const QString& text) {
        // Rows move as presets come and go: found again by its file
        m_presetModel->setDescription(m_presetModel->presetRowOf(path), text);
      });
    else
      editDescription({}, {});

    const auto buildPreview = [this](const Process::Preset& p) {
      delete m_previewChild;
      m_previewChild = nullptr;
      for(auto& lib : score::GUIAppContext().interfaces<LibraryInterfaceList>())
      {
        if((m_previewChild = lib.previewWidget(p, &m_preview)))
        {
          m_preview.layout()->addWidget(m_previewChild);
          m_preview.show();
          break;
        }
      }
    };
    buildPreview(preset);
    m_refreshPresetPreview = [this, buildPreview, p = preset] { buildPreview(p); };
#if defined(_WIN32)
    for(int i = 0; i < 100; i++)
    {
      QTimer::singleShot(i, this, [=, this] {
        if(filter_had_focus)
          filter->setFocus();
        else if(tree_had_focus)
          m_tv.setFocus();
      });
    }
#endif
  });
  updatePresetsSize();

  auto& presetLib = ctx.applicationPlugin<Process::ApplicationPlugin>();
  con(presetLib, &Process::ApplicationPlugin::savePreset, this,
      [&](const Process::ProcessModel* proc) {
    SCORE_ASSERT(proc);
    this->m_presetModel->savePreset(*proc);
  });
  con(presetLib, &Process::ApplicationPlugin::showPresets, this,
      [this](const Process::ProcessModel* proc) {
    if(proc)
      showPresets(*proc);
  });
  con(presetLib, &Process::ApplicationPlugin::currentPresetChanged, this,
      [this](const Process::ProcessModel* proc) {
    if(proc && proc == m_presetModel->target())
    {
      m_presetModel->refreshCurrent();
      m_presets.showCurrentPreset();
    }
  });
  connect(
      &m_presets, &PresetTreeView::loadRequested, this,
      [this](const Process::Preset& preset) {
    auto proc = m_presetModel->target();
    if(!proc)
      return;
    // The one being heard is kept; another is loaded as it is
    if(m_audition.active() && Process::isCurrentPreset(*proc, preset))
      m_audition.commit();
    else
    {
      m_audition.commit();
      Process::loadPreset(*proc, preset, score::IDocument::documentContext(*proc));
    }
    m_presetModel->refreshCurrent();
  });
  connect(&m_presets, &PresetTreeView::cancelRequested, this, [this] {
    if(!m_audition.active())
      return;
    m_audition.rollback();
    m_presetModel->refreshCurrent();
    m_presets.showCurrentPreset();
  });
  // Doing anything else keeps what is heard: a click elsewhere takes the
  // focus before it acts
  con(*qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* now) {
    if(m_audition.active() && now != &m_presets && !m_presets.isAncestorOf(now))
      m_audition.commit();
  });
}

void ProcessWidget::raisePanel()
{
  if(auto view = qobject_cast<score::View*>(score::GUIAppContext().mainWindow))
    view->showPanel(this);
}

void ProcessWidget::showPresets(const Process::ProcessModel& proc)
{
  m_audition.commit();
  raisePanel();

  // Its entry in the process tree, which a search there could hide
  auto idx = m_processModel->find(proc.concreteKey(), proc.effect());
  if(auto proxy = qobject_cast<QSortFilterProxyModel*>(m_tv.model()))
  {
    if(!proxy->mapFromSource(idx).isValid() && m_processFilter)
      m_processFilter->clear();
    idx = proxy->mapFromSource(idx);
  }
  m_choosingTarget = true;
  if(idx.isValid())
  {
    for(auto p = idx.parent(); p.isValid(); p = p.parent())
      m_tv.expand(p);
    m_tv.setCurrentIndex(idx);
    // Once the rows just opened are laid out
    QTimer::singleShot(0, &m_tv, [this] {
      m_tv.scrollTo(m_tv.currentIndex(), QAbstractItemView::PositionAtCenter);
    });
  }
  m_choosingTarget = false;

  // The presets are those of this very process: its script, its plug-in
  m_presetModel->setTarget(&proc);
  score::GUIAppContext().applicationPlugin<Process::ApplicationPlugin>().setPresetTarget(
      &proc);
  disconnect(m_targetGone);
  m_targetGone = connect(&proc, &QObject::destroyed, this, [this] { clearTarget(); });

  // It is the one selected while its presets load into it; deselected, the
  // library is browsed for any process again
  auto& sel = score::IDocument::documentContext(proc).selectionStack;
  score::SelectionDispatcher{sel}.select(proc);
  disconnect(m_targetDeselected);
  m_targetDeselected = connect(
      &sel, &score::SelectionStack::currentSelectionChanged, this,
      [this](const Selection&, const Selection&) {
    // Once what deselected it is done: undoing its creation deselects it on
    // the way, which must not put anything in the history meanwhile
    QTimer::singleShot(0, this, [this] {
      auto t = m_presetModel->target();
      if(!t)
        return;
      const auto now
          = score::IDocument::documentContext(*t).selectionStack.currentSelection();
      if(!ossia::any_of(now, [t](const auto& obj) { return obj.data() == t; }))
        clearTarget();
    });
  });
  const auto name = proc.metadata().getLabel().isEmpty() ? proc.metadata().getName()
                                                         : proc.metadata().getLabel();
  m_targetLabel.setText(tr("Presets: %1").arg(name));
  m_targetBar.show();
  m_presets.showCurrentPreset();
  // Typing looks for a preset at once; with none to search, the list
  updatePresetsSize();
  if(m_presetSearch && m_presetSearch->isVisibleTo(this))
  {
    m_presetSearch->setFocus(Qt::OtherFocusReason);
    m_presetSearch->selectAll();
  }
  else
  {
    m_presets.setFocus();
  }
}

void ProcessWidget::clearTarget()
{
  m_audition.commit();
  disconnect(m_targetGone);
  disconnect(m_targetDeselected);
  score::GUIAppContext().applicationPlugin<Process::ApplicationPlugin>().setPresetTarget(
      nullptr);
  m_presetModel->setTarget(nullptr);
  m_targetBar.hide();
}

void ProcessWidget::setNotice(const QString& html, std::function<void()> onActivated)
{
  m_noticeAction = std::move(onActivated);
  m_notice.setText(html);
  m_notice.setVisible(!html.isEmpty());
}

ProcessWidget::~ProcessWidget() { }

QSet<QString> PresetLibraryHandler::acceptedFiles() const noexcept
{
  return {"scp"};
}

QSet<QString> PresetLibraryHandler::acceptedMimeTypes() const noexcept
{
  return {score::mime::processpreset()};
}

void PresetLibraryHandler::setup(
    ProcessesItemModel& model, const score::GUIApplicationContext& ctx)
{
  presetLib = &ctx.applicationPlugin<Process::ApplicationPlugin>();
  processes = &ctx.interfaces<Process::ProcessFactoryList>();
  // Called at each scan of the library, which reads every preset again
  presetLib->clearPresets();
}

void PresetLibraryHandler::addPath(std::string_view path)
{
  if(auto p = Process::Preset::fromFile(
         *processes, QString::fromUtf8(path.data(), qsizetype(path.length()))))
    presetLib->addPreset(std::move(*p));
}

bool PresetLibraryHandler::onDrop(
    const QMimeData& mime, int row, int column, const QDir& parent)
{
  if(!mime.hasFormat(score::mime::processpreset()))
    return false;

  const auto data = mime.data(score::mime::processpreset());
  auto json = readJson(data);
  if(!json.IsObject() || !json.HasMember("Name") || !json["Name"].IsString())
    return true;

  // A name, not a path out of the folder it is dropped in
  const auto basename = QFileInfo{JsonValue{json["Name"]}.toString()}.fileName();
  if(basename.isEmpty())
    return false;
  const QString filename
      = score::addUniqueSuffix(parent.absolutePath() + "/" + basename + ".scp");

  // Its files as for a preset saved from the presets panel. A process is dragged
  // from the document being edited: its paths are relative to that one.
  if(processes)
  {
    if(auto p = Process::Preset::fromJson(*processes, data))
    {
      if(const auto* const proc = draggedProcess(mime))
      {
        const auto roots = score::pathRoots(score::IDocument::documentContext(*proc));
        if(auto files = Process::presetFiles(*proc, roots); !files.empty())
          return saveDroppedPreset(
              {std::move(*p), parent.absolutePath(), std::move(files), roots},
              [](const Process::Preset&) {});
      }
      // Of the library: its files are named for its new folder, and a <PROJECT>:
      // path is not of the document that is open
      std::vector<Process::PresetFile> files;
      for(const auto& file : std::as_const(p->files))
        files.push_back({.path = file});
      Process::PresetCopies copies;
      QString error;
      if(const auto stored = Process::storePresetFiles(
             *p, filename, files, Process::PresetFileMode::Keep, score::pathRoots(),
             copies, error);
         stored && (!files.empty() || stored->data != p->data))
        return writePresetData(filename, stored->toMimeData());
    }
  }
  return writePresetData(filename, data);
}


void ProcessWidget::editDescription(
    const QString& text, std::function<void(const QString&)> save)
{
  // What was typed for the previous item is saved before showing this one.
  commitDescription();
  m_saveDescription = std::move(save);
  m_descriptionShown = text;
  m_descriptionEdit->setPlainText(text);
  m_descriptionEdit->setVisible(bool(m_saveDescription));
  // Only the description that can be edited is shown, not the process's
  m_info->showDescription(!m_saveDescription);
}

void ProcessWidget::commitDescription()
{
  if(!m_saveDescription)
    return;
  const QString text = m_descriptionEdit->toPlainText().trimmed();
  if(text == m_descriptionShown)
    return;
  m_descriptionShown = text;
  // Saving can select another item, which replaces m_saveDescription while
  // it runs: what runs is a copy
  const auto save = m_saveDescription;
  save(text);
}

void ProcessWidget::updatePresetsSize()
{
  // A search that hides every preset keeps the list as it was: what is typed
  // is still to be seen and changed.
  const bool none = m_presetModel->rowCount({}) == 0 && m_presetSearch->text().isEmpty();
  m_presetSearch->setVisible(m_presetsApply && !none);

  auto lay = static_cast<QBoxLayout*>(layout());
  if(none)
  {
    // Room for its "No presets" line, and no more
    const int h = m_presets.fontMetrics().height() + 2 * m_presets.frameWidth() + 6;
    m_presets.setMinimumHeight(h);
    m_presets.setMaximumHeight(h);
    lay->setStretchFactor(&m_presets, 0);
  }
  else
  {
    m_presets.setMinimumHeight(100);
    m_presets.setMaximumHeight(QWIDGETSIZE_MAX);
    lay->setStretchFactor(&m_presets, 2);
  }
}
}
