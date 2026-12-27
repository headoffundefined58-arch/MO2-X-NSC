#include "nsc_conflict_delegate.h"

#include "imoinfo.h"
#include "imodinterface.h"
#include "imodlist.h"

#include <QAbstractItemView>
#include <QDir>
#include <QDirIterator>
#include <QHash>
#include <QHeaderView>
#include <QMainWindow>
#include <QSet>
#include <QTreeView>

namespace {

constexpr int kConflictColumn = 1;
constexpr char kWhitelistFile[] = "nsc_mod.json";

// MO2 自己从 VFS 冲突检测中排除的根文件（src/directoryrefresher.cpp::cleanStructure）。
bool isMo2IgnoredPath(const QString& rel)
{
  const QString lower = rel.toLower();
  if (lower == kWhitelistFile || lower == QStringLiteral("meta.ini") ||
      lower == QStringLiteral("readme.txt")) {
    return true;
  }
  const int slash = lower.indexOf('/');
  const QString top = slash < 0 ? lower : lower.left(slash);
  if (top == QStringLiteral("fomod")) return true;
  // .mohidden 文件/目录：MO2 冲突检测同样跳过。
  const auto parts = lower.split('/');
  for (const QString& part : parts) {
    if (part.endsWith(QStringLiteral(".mohidden"))) return true;
  }
  return false;
}

QStringList activeMods(MOBase::IOrganizer* organizer)
{
  if (!organizer || !organizer->modList()) return QStringList();
  MOBase::IModList* list = organizer->modList();
  QStringList out;
  for (const QString& name : list->allModsByProfilePriority()) {
    if (list->state(name) & MOBase::IModList::STATE_ACTIVE) {
      out.append(name);
    }
  }
  return out;
}

QStringList modRelativeFiles(const QString& modDir)
{
  QStringList files;
  QDirIterator it(modDir, QDir::Files | QDir::Hidden | QDir::NoSymLinks,
                  QDirIterator::Subdirectories);
  while (it.hasNext()) {
    const QString rel =
        QDir(modDir).relativeFilePath(it.next()).replace('\\', '/').toLower();
    if (!isMo2IgnoredPath(rel)) files.append(rel);
  }
  return files;
}

}  // namespace

NscConflictWhitelistDelegate::NscConflictWhitelistDelegate(
    QStyledItemDelegate* base, MOBase::IOrganizer* organizer, QObject* parent)
    : QStyledItemDelegate(parent), m_base(base), m_organizer(organizer)
{}

void NscConflictWhitelistDelegate::invalidateCache()
{
  m_cacheDirty = true;
}

QString NscConflictWhitelistDelegate::resolveInternalName(
    const QModelIndex& index) const
{
  if (!index.isValid() || !m_organizer || !m_organizer->modList()) return QString();
  const QString shown =
      index.model()->data(index.siblingAtColumn(0), Qt::DisplayRole).toString();
  if (shown.isEmpty()) return QString();
  MOBase::IModList* list = m_organizer->modList();
  if (auto* mod = list->getMod(shown)) return mod->name();
  for (const QString& internal : activeMods(m_organizer)) {
    if (internal.compare(shown, Qt::CaseInsensitive) == 0 ||
        list->displayName(internal).compare(shown, Qt::CaseInsensitive) == 0) {
      return internal;
    }
  }
  return QString();
}

void NscConflictWhitelistDelegate::rebuildCache() const
{
  m_suppressed.clear();
  m_cacheDirty = false;
  if (!m_organizer) return;

  const QString modsDir = m_organizer->basePath() + QStringLiteral("/mods");
  const QStringList mods = activeMods(m_organizer);
  QHash<QString, QSet<QString>> modFiles;
  QHash<QString, int> pathOwners;

  for (const QString& name : mods) {
    const QStringList files = modRelativeFiles(modsDir + QStringLiteral("/") + name);
    QSet<QString> set(files.begin(), files.end());
    modFiles.insert(name, set);
    for (const QString& f : set) {
      ++pathOwners[f];
    }
  }

  for (const QString& name : mods) {
    bool realConflict = false;
    for (const QString& f : modFiles.value(name)) {
      if (pathOwners.value(f, 0) > 1) {
        realConflict = true;
        break;
      }
    }
    if (!realConflict) m_suppressed.insert(name);
  }
}

void NscConflictWhitelistDelegate::paint(QPainter* painter,
                                         const QStyleOptionViewItem& option,
                                         const QModelIndex& index) const
{
  if (!m_base) {
    QStyledItemDelegate::paint(painter, option, index);
    return;
  }
  if (m_cacheDirty) rebuildCache();

  const QString modName = resolveInternalName(index);
  if (!modName.isEmpty() && m_suppressed.contains(modName)) {
    // 用无效 index 让 MO2 原生委托只画背景，不画任何冲突图标。
    m_base->paint(painter, option, QModelIndex());
    return;
  }
  m_base->paint(painter, option, index);
}

QSize NscConflictWhitelistDelegate::sizeHint(const QStyleOptionViewItem& option,
                                             const QModelIndex& index) const
{
  if (m_base) return m_base->sizeHint(option, index);
  return QStyledItemDelegate::sizeHint(option, index);
}

void installNscConflictWhitelist(QMainWindow* window,
                                 MOBase::IOrganizer* organizer)
{
  if (!window || !organizer) return;
  QAbstractItemView* modView = nullptr;
  for (QAbstractItemView* v : window->findChildren<QAbstractItemView*>()) {
    if (qobject_cast<QHeaderView*>(v)) continue;
    if (v->objectName().contains(QStringLiteral("modList"),
                                 Qt::CaseInsensitive)) {
      modView = v;
      break;
    }
  }
  if (!modView) return;

  auto* tree = qobject_cast<QTreeView*>(modView);
  if (tree) {
    if (auto* header = tree->header()) {
      if (header->count() > kConflictColumn) {
        const QString title =
            header->model()
                ? header->model()
                      ->headerData(kConflictColumn, Qt::Horizontal, Qt::DisplayRole)
                      .toString()
                      .trimmed()
                : QString();
        if (!title.isEmpty() && title != QStringLiteral("冲突") &&
            title.compare(QStringLiteral("Conflicts"), Qt::CaseInsensitive) != 0) {
          return;
        }
      }
    }
  }

  if (qobject_cast<NscConflictWhitelistDelegate*>(
          modView->itemDelegateForColumn(kConflictColumn))) {
    return;
  }
  auto* base = qobject_cast<QStyledItemDelegate*>(
      modView->itemDelegateForColumn(kConflictColumn));
  if (!base) return;
  modView->setItemDelegateForColumn(
      kConflictColumn,
      new NscConflictWhitelistDelegate(base, organizer, modView));
  modView->viewport()->update();
}

void refreshNscConflictWhitelist(QMainWindow* window,
                                 MOBase::IOrganizer* organizer)
{
  if (!window || !organizer) return;
  installNscConflictWhitelist(window, organizer);
  for (QAbstractItemView* v : window->findChildren<QAbstractItemView*>()) {
    if (qobject_cast<QHeaderView*>(v)) continue;
    if (!v->objectName().contains(QStringLiteral("modList"),
                                  Qt::CaseInsensitive)) {
      continue;
    }
    if (auto* delegate = qobject_cast<NscConflictWhitelistDelegate*>(
            v->itemDelegateForColumn(kConflictColumn))) {
      delegate->invalidateCache();
      v->viewport()->update();
    }
    break;
  }
}
