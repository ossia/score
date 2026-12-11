#include "ProcessesItemModel.hpp"

#include <Library/Snippet.hpp>

#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Library/LibraryInterface.hpp>
#include <Library/LibrarySettings.hpp>
#include <Library/PresetFile.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/tools/CancellationToken.hpp>
#include <score/tools/RecursiveWatch.hpp>

#include <QElapsedTimer>
#include <QFileInfo>
#include <QIcon>
#include <QMimeData>
#include <QPointer>
#include <QSet>
#include <QUrl>
#include <QThreadPool>
#include <QTimer>

#include <atomic>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Library::ProcessesItemModel)

namespace Library
{
namespace
{
QStringList aliases(QStringView name)
{
  struct Words { QLatin1StringView name, terms; };
  static constexpr Words words[]{
      {QLatin1StringView{"chromakey"}, QLatin1StringView{"color to alpha|colour to alpha"}},
      {QLatin1StringView{"combineinlets"}, QLatin1StringView{"array|combine array"}}};
  for(const auto& entry : words)
  {
    qsizetype i = 0;
    for(const auto c : name)
    {
      if(c.isSpace() || c == '_' || c == '-') continue;
      if(i == entry.name.size() || c.toCaseFolded() != entry.name.at(i)) { i = -1; break; }
      ++i;
    }
    if(i == entry.name.size()) return {entry.terms.toString()};
  }
  return {};
}

struct LibraryNameSort
{
  bool operator()(const QString& lhs, const Library::ProcessData& rhs) const noexcept
  {
    return QString::compare(lhs, rhs.prettyName, Qt::CaseInsensitive) < 0;
  }
  bool operator()(const Library::ProcessData& lhs, const QString& rhs) const noexcept
  {
    return QString::compare(lhs.prettyName, rhs, Qt::CaseInsensitive) < 0;
  }
  bool operator()(
      const Library::ProcessData& lhs, const Library::ProcessData& rhs) const noexcept
  {
    return QString::compare(lhs.prettyName, rhs.prettyName, Qt::CaseInsensitive) < 0;
  }
};

ProcessNode* findChildByName(ProcessNode& parent, const QString& name) noexcept
{
  for(auto& child : parent)
    if(QString::compare(child.prettyName, name, Qt::CaseInsensitive) == 0)
      return &child;
  return nullptr;
}

// Recursively turn staged data into a detached node subtree, children sorted.
ProcessNode toNode(StagedNode&& staged) noexcept
{
  ProcessNode n{std::move(staged.data), nullptr};
  for(auto& c : staged.children)
  {
    auto it = std::lower_bound(n.begin(), n.end(), c.data.prettyName, LibraryNameSort{});
    n.emplace(it, toNode(std::move(c)));
  }
  return n;
}

struct SearchEntry
{
  QString terms;
  std::shared_ptr<const Process::Descriptor> descriptor;
};

SearchEntry searchEntry(Process::Descriptor desc, QStringView prettyName)
{
  QStringList parts{desc.prettyName, desc.description, desc.categoryText, desc.author};
  parts += aliases(prettyName);
  parts += desc.tags;
  parts.removeAll(QString{});
  parts.removeDuplicates();
  return {parts.join(u'|'), std::make_shared<const Process::Descriptor>(std::move(desc))};
}

void applySearchEntry(ProcessNode& node, SearchEntry&& e)
{
  if(!node.searchText.isEmpty())
    node.searchText += QLatin1Char('|');
  node.searchText += e.terms;
  node.descriptor = std::move(e.descriptor);
}
}

struct ProcessesItemModel::SearchIndexRun
{
  std::atomic_bool aborted{};
  int remaining{};
  QSet<const ProcessNode*> removed;

  bool accepts(const ProcessNode* node) const noexcept
  {
    return !aborted && !removed.contains(node);
  }
};

ProcessesItemModel::ProcessesItemModel(
    const score::GUIApplicationContext& ctx, QObject* parent)
    : TreeNodeBasedItemModel<ProcessNode>{parent}
    , context{ctx}
    , m_searchIndexToken{score::CancellationToken::create()}
{
  auto& procs = ctx.interfaces<Process::ProcessFactoryList>();
  procs.added.connect<&ProcessesItemModel::on_newPlugin>(*this);

  connect(this, &QAbstractItemModel::modelAboutToBeReset, this, [this] {
    if(m_searchIndexRun)
      m_searchIndexRun->aborted = true;
  });
  connect(
      this, &QAbstractItemModel::rowsAboutToBeRemoved, this,
      [this](const QModelIndex& parent, int first, int last) {
    if(!m_searchIndexRun || m_searchIndexRun->aborted)
      return;
    auto& removed = m_searchIndexRun->removed;
    auto mark = [&](auto&& self, const ProcessNode& node) -> void {
      removed.insert(&node);
      for(const auto& child : node)
        self(self, child);
    };
    auto& p = nodeFromModelIndex(parent);
    for(int row = first; row <= last && row < p.childCount(); ++row)
      mark(mark, p.childAt(row));
  });

  m_searchNotifyTimer.setSingleShot(true);
  m_searchNotifyTimer.setInterval(250);
  connect(&m_searchNotifyTimer, &QTimer::timeout, this, &ProcessesItemModel::searchIndexChanged);
  m_searchIndexTimer.setSingleShot(true);
  m_searchIndexTimer.setInterval(250);
  connect(&m_searchIndexTimer, &QTimer::timeout, this, [this] { indexForSearch(); });
  auto scheduleIndex = [this] {
    if(!m_searchIndexTimer.isActive())
      m_searchIndexTimer.start();
  };
  connect(this, &QAbstractItemModel::modelReset, this, scheduleIndex);
  connect(this, &QAbstractItemModel::rowsInserted, this, scheduleIndex);

  auto& lib = context.settings<Library::Settings::Model>();
  con(lib, &Library::Settings::Model::RootPathChanged, this, &ProcessesItemModel::rescan);
  con(lib, &Library::Settings::Model::rescanLibrary, this, &ProcessesItemModel::rescan);
  rescan();
}

ProcessesItemModel::~ProcessesItemModel()
{
  if(m_searchIndexRun)
    m_searchIndexRun->aborted = true;
  m_searchIndexToken->cancel();
}

void ProcessesItemModel::indexForSearch()
{
  if(m_searchIndexToken->cancelled())
    return;
  if(m_searchIndexRun)
  {
    m_searchIndexPending = true;
    return;
  }
  m_searchIndexPending = false;

  auto background = std::make_shared<std::vector<SearchIndexItem>>();
  auto foreground = std::make_shared<std::vector<SearchIndexItem>>();
  auto& factories = context.interfaces<Process::ProcessFactoryList>();
  auto collect = [&](auto&& self, ProcessNode& node) -> void {
    if(node.key != Process::ProcessModelFactory::ConcreteKey{} && !node.descriptor)
    {
      if(auto* f = factories.get(node.key))
        (f->descriptorIsThreadSafe() ? background : foreground)
            ->push_back({&node, f, node.customData, node.prettyName});
    }
    for(auto& child : node)
      self(self, child);
  };
  collect(collect, m_root);

  if(background->empty() && foreground->empty())
    return;

  auto run = std::make_shared<SearchIndexRun>();
  run->remaining = 2;
  m_searchIndexRun = run;

  indexOnGuiThread(run, std::move(foreground), 0);

  QThreadPool::globalInstance()->start(
      [this, items = std::move(background), run, token = m_searchIndexToken] {
    constexpr std::size_t packetSize = 100;
    struct Result
    {
      ProcessNode* node;
      SearchEntry entry;
    };
    std::vector<Result> packet;
    packet.reserve(packetSize);

    auto flush = [&] {
      if(packet.empty())
        return;
      token->run([&] {
        QMetaObject::invokeMethod(
            this, [this, run, packet = std::move(packet)]() mutable {
          if(run != m_searchIndexRun)
            return;
          for(auto& [node, entry] : packet)
            if(run->accepts(node))
              applySearchEntry(*node, std::move(entry));
          if(!m_searchNotifyTimer.isActive())
            m_searchNotifyTimer.start();
        }, Qt::QueuedConnection);
      });
      packet.clear();
      packet.reserve(packetSize);
    };

    for(const SearchIndexItem& item : *items)
    {
      if(run->aborted)
        break;
      Process::Descriptor desc;
      if(!token->run([&] { desc = item.factory->descriptor(item.customData); }))
        return;

      packet.push_back({item.node, searchEntry(std::move(desc), item.prettyName)});
      if(packet.size() >= packetSize)
        flush();
    }
    if(!run->aborted)
      flush();

    token->run([&] {
      QMetaObject::invokeMethod(
          this, [this, run] { finishSearchIndexPart(run); }, Qt::QueuedConnection);
    });
  });
}

void ProcessesItemModel::indexOnGuiThread(
    std::shared_ptr<SearchIndexRun> run,
    std::shared_ptr<std::vector<SearchIndexItem>> items, std::size_t first)
{
  if(run != m_searchIndexRun)
    return;

  QElapsedTimer slice;
  slice.start();
  std::size_t i = first;
  for(; i < items->size() && !run->aborted && slice.elapsed() < 8; ++i)
  {
    const auto& item = (*items)[i];
    if(run->removed.contains(item.node))
      continue;
    applySearchEntry(
        *item.node, searchEntry(item.factory->descriptor(item.customData), item.prettyName));
  }

  if(i > first && !m_searchNotifyTimer.isActive())
    m_searchNotifyTimer.start();

  if(i < items->size() && !run->aborted)
  {
    QTimer::singleShot(0, this, [this, run = std::move(run), items = std::move(items), i] {
      indexOnGuiThread(run, items, i);
    });
  }
  else
  {
    finishSearchIndexPart(run);
  }
}

void ProcessesItemModel::finishSearchIndexPart(const std::shared_ptr<SearchIndexRun>& run)
{
  if(run != m_searchIndexRun || --run->remaining > 0)
    return;

  m_searchIndexRun.reset();
  m_searchNotifyTimer.stop();
  searchIndexChanged();
  if(m_searchIndexPending || run->aborted)
    m_searchIndexTimer.start();
}

ProcessNode& ProcessesItemModel::addCategory(const QString& c)
{
  auto split = c.split("/");
  auto icon = Process::getCategoryIcon(split[0]);

  auto* node = &m_root;
  for(QString& cat : split)
  {
    // First try to find the existing node.
    bool found = false;
    for(auto& n : *node)
    {
      if(n.prettyName == cat)
      {
        node = &n;
        found = true;
        icon = {}; // Icon only the first time
        break;
      }
    }
    if(found)
      continue;

    // Otherwise add it

    auto pos = std::lower_bound(node->begin(), node->end(), cat, LibraryNameSort{});
    const int row = std::distance(node->begin(), pos);
    if(!m_inReset) beginInsertRows(indexFromNode(*node), row, row);
    auto& new_node = node->emplace(pos, ProcessData{{{}, cat, {}}, icon}, node);
    if(!m_inReset) endInsertRows();
    node = &new_node;
    icon = {}; // Icon only the first time
  }

  return *node;
}

void ProcessesItemModel::rescan()
{
  auto& procs = context.interfaces<Process::ProcessFactoryList>();

  ossia::flat_map<QString, ossia::flat_map<QString, Process::ProcessModelFactory*>>
      sorted;
  sorted.reserve(100);
  for(Process::ProcessModelFactory& proc : procs)
  {
    static_assert((1LL << 63) == (1ULL << 63));
    static_assert(sizeof(Process::ProcessFlags::Deprecated) == sizeof(1ULL));
    static_assert(sizeof(1ULL) == sizeof(uint64_t));
    if(!(proc.flags() & Process::ProcessFlags::Deprecated))
      sorted[proc.category()][proc.prettyName()] = &proc;
  }

  // Entries queued by a scan that predates this rescan target nodes that are
  // about to be destroyed: drop them.
  m_watch.reset();
  m_generation++;
  m_files.clear();
  m_pending.clear();
  m_anchors.clear();

  auto& lib_setup = context.interfaces<Library::LibraryInterfaceList>();

  beginResetModel();
  m_inReset = true;
  m_root = ProcessNode{};
  for(auto& e : sorted)
  {
    auto& cat = addCategory(e.first);

    for(const auto& [_, p] : e.second)
    {
      auto& node = cat.emplace_back(
          ProcessData{{p->concreteKey(), p->prettyName(), {}}, QIcon{}}, &cat);
      m_anchors[p->concreteKey()] = &node;
    }
  }

  // Handler setup runs while the model is still resetting: bulk populators
  // (plugin databases) insert whole subtrees here, and doing it inside the
  // reset envelope is what makes those insertions legal without signals.
  for(auto& lib : lib_setup)
    lib.setup(*this, context);

  m_inReset = false;
  endResetModel();

  auto& libsettings = context.settings<Library::Settings::Model>();

  auto libpath = libsettings.getPackagesPath();

  auto& w = m_watch;
  w.setWatchedFolder(libpath.toStdString());

  for(auto& lib : lib_setup)
  {
    for(const QString& ext : lib.acceptedFiles())
    {
      score::RecursiveWatch::AsyncCallbacks cbs;
      cbs.filter = [&lib, model = QPointer{this},
                    gen = m_generation](std::string_view path) -> std::function<void()> {
        // Worker thread: pure scan. The commit closure only carries data and
        // publishes it on the GUI thread; a rescan in between just drops it.
        if(auto entry = lib.scanPath(path))
        {
          entry->node.data.sourcePath = QString::fromUtf8(path.data(), qsizetype(path.size()));
          return [model, gen, e = std::move(*entry)]() mutable {
            if(model)
              model->publish(std::move(e), gen);
          };
        }
        // Handlers that commit outside this model (e.g. the QML module panel,
        // the preset library).
        return lib.asyncAddPath(path);
      };
      cbs.removed = [&lib, model = QPointer{this}, gen = m_generation](std::string_view path) {
        if(!model || model->generation() != gen) return;
        model->removeSource(QString::fromUtf8(path.data(), qsizetype(path.size())));
        lib.removePath(path);
      };
      w.registerWatch(ext.toStdString(), std::move(cbs));
    }
  }

  w.watchAsync(this);
}

void ProcessesItemModel::on_newPlugin(const score::InterfaceBase& base)
{
  auto& fact = static_cast<const Process::ProcessModelFactory&>(base);
  if(fact.flags() & Process::ProcessFlags::Deprecated)
    return;

  auto* cat = &addCategory(fact.category());

  const QString name = fact.prettyName();
  auto pos = std::lower_bound(cat->begin(), cat->end(), name, LibraryNameSort{});
  const int row = std::distance(cat->begin(), pos);
  beginInsertRows(indexFromNode(*cat), row, row);
  auto& node
      = cat->emplace(pos, ProcessData{{fact.concreteKey(), name, {}}, QIcon{}}, cat);
  endInsertRows();
  m_anchors[fact.concreteKey()] = &node;
}

QModelIndex ProcessesItemModel::find(const Process::ProcessModelFactory::ConcreteKey& k)
{
  if(auto it = m_anchors.find(k); it != m_anchors.end())
    return indexFromNode(*it->second);
  return QModelIndex{};
}

QModelIndex ProcessesItemModel::find(
    const Process::ProcessModelFactory::ConcreteKey& k, const QString& customData)
{
  if(!customData.isEmpty())
  {
    const ProcessNode* found{};
    m_root.visit([&](const ProcessNode& n) {
      if(!found && n.key == k && n.customData == customData)
        found = &n;
    });
    if(found)
      return indexFromNode(const_cast<ProcessNode&>(*found));
  }
  return find(k);
}

QModelIndex ProcessesItemModel::indexFromNode(ProcessNode& n)
{
  if(&n == &m_root)
    return QModelIndex{};
  auto parent = n.parent();
  SCORE_ASSERT(parent);
  const int row = parent->indexOfChild(&n);
  SCORE_ASSERT(row != -1);
  return createIndex(row, 0, &n);
}

void ProcessesItemModel::publish(ProcessEntry&& entry)
{
  publish(std::move(entry), m_generation);
}

void ProcessesItemModel::publish(ProcessEntry&& entry, uint64_t generation)
{
  if(generation != m_generation)
    return;
  if(!entry.node.data.sourcePath.isEmpty())
  {
    auto& files = m_files[entry.rootKey];
    if(files.contains(entry.node.data.sourcePath)) return;
    files.insert(entry.node.data.sourcePath, nullptr);
  }
  m_pending.push_back(PendingEntry{std::move(entry), generation});
  scheduleFlush();
}

void ProcessesItemModel::scheduleFlush()
{
  if(m_flushQueued)
    return;
  m_flushQueued = true;
  // 0-timer: all the publishes of one RecursiveWatch batch (they arrive in a
  // single event-loop turn) coalesce into one flush.
  QTimer::singleShot(0, this, [this] { flushPending(); });
}

void ProcessesItemModel::flushPending()
{
  m_flushQueued = false;
  if(m_pending.empty())
    return;

  auto pending = std::move(m_pending);
  m_pending.clear();

  // Group runs of consecutive entries sharing anchor + category chain: the
  // filesystem scan delivers directory contents consecutively, so this makes
  // one insert per directory, not one per file.
  std::size_t i = 0;
  while(i < pending.size())
  {
    if(pending[i].generation != m_generation)
    {
      i++;
      continue;
    }
    std::size_t j = i + 1;
    while(
        j < pending.size() && pending[j].generation == m_generation
        && pending[j].entry.rootKey == pending[i].entry.rootKey
        && pending[j].entry.categoryPath == pending[i].entry.categoryPath)
      j++;

    publishRun(&pending[i], j - i);
    i = j;
  }
}

void ProcessesItemModel::publishRun(PendingEntry* entries, std::size_t count)
{
  SCORE_ASSERT(count > 0);
  auto anchor_it = m_anchors.find(entries[0].entry.rootKey);
  if(anchor_it == m_anchors.end())
    return; // Not a registered process: nothing to attach to.

  // Walk the existing part of the category chain.
  ProcessNode* parent = anchor_it->second;
  const QStringList& path = entries[0].entry.categoryPath;
  int existing = 0;
  for(; existing < path.size(); existing++)
  {
    auto child = findChildByName(*parent, path[existing]);
    if(!child)
      break;
    parent = child;
  }

  if(existing < path.size())
  {
    // The rest of the chain does not exist: build it detached, hang every
    // entry under the leaf, splice the whole thing with a single insert.
    ProcessNode staged{ProcessData{{{}, path[existing], {}}, {}}, nullptr};
    ProcessNode* leaf = &staged;
    for(int c = existing + 1; c < path.size(); c++)
      leaf = &leaf->emplace_back(ProcessData{{{}, path[c], {}}, {}}, leaf);

    for(std::size_t e = 0; e < count; e++)
    {
      auto node = toNode(std::move(entries[e].entry.node));
      auto it = std::lower_bound(
          leaf->begin(), leaf->end(), node.prettyName, LibraryNameSort{});
      registerFile(leaf->emplace(it, std::move(node)), entries[0].entry.rootKey);
    }

    auto pos = std::lower_bound(
        parent->begin(), parent->end(), staged.prettyName, LibraryNameSort{});
    const int row = std::distance(parent->begin(), pos);
    beginInsertRows(indexFromNode(*parent), row, row);
    parent->emplace(pos, std::move(staged));
    endInsertRows();
    return;
  }

  // The full chain exists: insert the entries as contiguous sorted sub-runs.
  std::vector<ProcessNode> nodes;
  nodes.reserve(count);
  for(std::size_t e = 0; e < count; e++)
    nodes.push_back(toNode(std::move(entries[e].entry.node)));
  std::sort(nodes.begin(), nodes.end(), LibraryNameSort{});

  const QModelIndex parentIndex = indexFromNode(*parent);
  auto it = parent->begin();
  int row = 0;
  std::size_t n = 0;
  while(n < nodes.size())
  {
    // Advance to the sorted insertion point of nodes[n].
    while(it != parent->end() && LibraryNameSort{}(*it, nodes[n]))
    {
      ++it;
      ++row;
    }
    // Everything that sorts before (or equal to) the sibling at `it` forms
    // one contiguous range.
    std::size_t last = n;
    while(last < nodes.size()
          && (it == parent->end() || !LibraryNameSort{}(*it, nodes[last])))
      last++;

    beginInsertRows(parentIndex, row, row + int(last - n) - 1);
    for(; n < last; n++)
    {
      registerFile(parent->insert(it, std::move(nodes[n])), entries[0].entry.rootKey);
      ++row;
    }
    endInsertRows();
  }
}

void ProcessesItemModel::registerFile(ProcessNode& node, const Process::ProcessModelFactory::ConcreteKey& anchor)
{
  if(!node.sourcePath.isEmpty()) m_files[anchor][node.sourcePath] = &node;
}

void ProcessesItemModel::removeSource(const QString& path)
{
  for(auto& [key, files] : m_files)
  {
    auto it = files.find(path);
    if(it == files.end()) continue;
    auto* node = it.value();
    files.erase(it);
    if(!node)
    {
      std::erase_if(m_pending, [&](const PendingEntry& p) {
        return p.entry.rootKey == key && p.entry.node.data.sourcePath == path;
      });
      continue;
    }
    auto* anchor = m_anchors.find(key)->second;
    while(node != anchor)
    {
      auto& parent = *node->parent();
      const auto pos = parent.iterOfChild(node);
      const int row = std::distance(parent.begin(), pos);
      beginRemoveRows(indexFromNode(parent), row, row);
      parent.erase(pos);
      endRemoveRows();
      if(parent.hasChildren()) break;
      node = &parent;
    }
  }
}

void ProcessesItemModel::replaceChildren(
    const Process::ProcessModelFactory::ConcreteKey& key,
    std::vector<StagedNode> children)
{
  auto anchor_it = m_anchors.find(key);
  if(anchor_it == m_anchors.end())
    return;
  ProcessNode& parent = *anchor_it->second;
  m_files.erase(key);

  if(m_inReset)
  {
    // rescan() already wraps the whole model in a reset: mutate directly.
    parent.resize(0);
    for(auto& c : children)
      parent.push_back(toNode(std::move(c)));
    return;
  }

  const QModelIndex parentIndex = indexFromNode(parent);
  if(const int n = parent.childCount(); n > 0)
  {
    beginRemoveRows(parentIndex, 0, n - 1);
    parent.resize(0);
    endRemoveRows();
  }

  if(!children.empty())
  {
    beginInsertRows(parentIndex, 0, int(children.size()) - 1);
    for(auto& c : children)
      parent.push_back(toNode(std::move(c)));
    endInsertRows();
  }
}

void ProcessesItemModel::addContainer(
    const Process::ProcessModelFactory::ConcreteKey& key, const QString& name,
    const QIcon& icon)
{
  const auto pos = std::lower_bound(m_root.begin(), m_root.end(), name, LibraryNameSort{});
  const int row = std::distance(m_root.begin(), pos);
  if(!m_inReset)
    beginInsertRows(QModelIndex{}, row, row);
  // An empty key: the branch itself creates nothing.
  auto& node = m_root.emplace(pos, ProcessData{{{}, name, {}}, icon}, &m_root);
  if(!m_inReset)
    endInsertRows();
  m_anchors[key] = &node;
}

void ProcessesItemModel::setSearchText(
    const Process::ProcessModelFactory::ConcreteKey& key, const QString& customData,
    const QString& text)
{
  // Only below the branch of that kind, where its files are listed
  const auto anchor = m_anchors.find(key);
  if(anchor == m_anchors.end())
    return;
  const auto set = [&](const auto& self, ProcessNode& parent) -> void {
    for(ProcessNode& n : parent)
    {
      if(n.key == key && n.customData == customData)
      {
        n.searchText = text;
        // What the search matches changed: it is filtered again
        const auto idx = indexFromNode(n);
        dataChanged(idx, idx);
      }
      self(self, n);
    }
  };
  set(set, *anchor->second);
}

void ProcessesItemModel::clearAnchorKey(
    const Process::ProcessModelFactory::ConcreteKey& key)
{
  auto anchor_it = m_anchors.find(key);
  if(anchor_it == m_anchors.end())
    return;
  anchor_it->second->key = {};
  if(!m_inReset)
  {
    const auto idx = indexFromNode(*anchor_it->second);
    dataChanged(idx, idx);
  }
}

ProcessNode& ProcessesItemModel::rootNode()
{
  return m_root;
}

const ProcessNode& ProcessesItemModel::rootNode() const
{
  return m_root;
}

int ProcessesItemModel::columnCount(const QModelIndex& parent) const
{
  return 1;
}

QVariant ProcessesItemModel::data(const QModelIndex& index, int role) const
{
  const auto& node = nodeFromModelIndex(index);
  switch(role)
  {
    case Qt::DisplayRole:
    case Qt::EditRole:
      return node.prettyName;
    case Qt::DecorationRole:
      return node.icon;
  }
  return QVariant{};
}

QVariant
ProcessesItemModel::headerData(int section, Qt::Orientation orientation, int role) const
{
  return {};
}

Qt::ItemFlags ProcessesItemModel::flags(const QModelIndex& index) const
{
  if(!index.isValid())
    return Qt::NoItemFlags;

  Qt::ItemFlags f;

  const auto& node = nodeFromModelIndex(index);
  if(node.key == Process::ProcessModelFactory::ConcreteKey{})
    f = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
  else
    f = Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled;

  if(node.key == snippetKey() && isUserLibraryFile(node.customData))
    f |= Qt::ItemIsEditable;

  return f;
}

bool ProcessesItemModel::setData(const QModelIndex& index, const QVariant& value, int role)
{
  if(!index.isValid() || role != Qt::EditRole)
    return false;
  auto& node = nodeFromModelIndex(index);
  if(node.key != snippetKey())
    return false;

  const QString name = value.toString().trimmed();
  if(name == node.prettyName || !isValidForFilename(name)
     || !isUserLibraryFile(node.customData))
    return false;

  const QFileInfo old{node.customData};
  const QString path
      = old.absolutePath() + "/" + name + "." + old.suffix();
  // Only the case changing is the same file on a case-insensitive disk
  const bool sameFile
      = QFileInfo{path}.canonicalFilePath() == old.canonicalFilePath();
  if(QFileInfo::exists(path) && !sameFile)
    return false;
  if(!QFile::rename(old.absoluteFilePath(), path))
    return false;

  auto& files = m_files[snippetKey()];
  files.remove(node.sourcePath);
  node.sourcePath = path;
  files.insert(path, &node);
  node.customData = path;
  node.prettyName = name;
  dataChanged(index, index);

  // Where its new name sorts among the others
  auto& parent = *node.parent();
  const int from = parent.indexOfChild(&node);
  int to = 0;
  for(auto& sibling : parent)
    if(&sibling != &node && LibraryNameSort{}(sibling, node))
      to++;
  if(to != from)
  {
    const int before = to > from ? to + 1 : to;
    const auto parentIndex = index.parent();
    beginMoveRows(parentIndex, from, from, parentIndex, before);
    parent.moveChild(from, before);
    endMoveRows();
  }
  return true;
}

QStringList ProcessesItemModel::mimeTypes() const
{
  return {score::mime::processdata()};
}

QMimeData* ProcessesItemModel::mimeData(const QModelIndexList& indexes) const
{
  // Only 1 index for now
  QMimeData* mimeData = new QMimeData;

  const auto& index = indexes.first();
  const auto& node = nodeFromModelIndex(index);
  if(node.key == snippetKey())
  {
    // A snippet is dropped as its file, wherever a .scenario file can go.
    mimeData->setUrls({QUrl::fromLocalFile(node.customData)});
    return mimeData;
  }
  MimeReader<Process::ProcessData>{*mimeData}.serialize(node);
  return mimeData;
}

Qt::DropActions ProcessesItemModel::supportedDragActions() const
{
  return Qt::CopyAction;
}

}
