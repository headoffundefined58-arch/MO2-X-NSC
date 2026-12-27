#include "nsc_conflict_delegate.h"

#include "imoinfo.h"

#include <QAbstractItemView>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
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
  const auto parts = lower.split('/');
  for (const QString& part : parts) {
    if (part.endsWith(QStringLiteral(".mohidden"))) return true;
  }
  return false;
}

// 只读磁盘上的 modlist.txt，避免插件在绘制/回调期重入 MO2 的 IModList API。
QStringList activeMods(const QString& basePath)
{
  const QDir profiles(basePath + QStringLiteral("/profiles"));
  QString modlist;
  qint64 newest = -1;
  for (const QFileInfo& fi :
       profiles.entryInfoList(QStringList{QStringLiteral("modlist.txt")},
                              QDir::Files, QDir::Time)) {
    if (fi.lastModified().toMSecsSinceEpoch() > newest) {
      newest = fi.lastModified().toMSecsSinceEpoch();
      modlist = fi.absoluteFilePath();
    }
  }
  if (modlist.isEmpty()) return QStringList();
  QFile f(modlist);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return QStringList();
  QStringList out;
  while (!f.atEnd()) {
    const QString line = QString::fromUtf8(f.readLine()).trimmed();
    if (line.startsWith('+')) out.append(line.mid(1).trimmed());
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

void NscConflictWhitelistDelegate::recompute()
{
  m_suppressed.clear();
  m_displayToInternal.clear();
  if (!m_organizer) return;

  const QString basePath = m_organizer->basePath();
  const QString modsDir = basePath + QStringLiteral("/mods");
  const QStringList mods = activeMods(basePath);
  QHash<QString, QSet<QString>> modFiles;
  QHash<QString, int> pathOwners;

  for (const QString& name : mods) {
    m_displayToInternal.insert(name, name);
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
  // paint() 内严禁调用 MO2 API 或扫描磁盘：重入会破坏 MO2 的模组模型。
  if (index.isValid() && m_displayToInternal.size() > 0) {
    const QString shown =
        index.model()->data(index.siblingAtColumn(0), Qt::DisplayRole).toString();
    const QString internal = m_displayToInternal.value(shown);
    if (!internal.isEmpty() && m_suppressed.contains(internal)) {
      // 直接画标准背景/文本，不调用 MO2 冲突图标委托，也不传无效 index。
      QStyledItemDelegate::paint(painter, option, index);
      return;
    }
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

  if (auto* existing = qobject_cast<NscConflictWhitelistDelegate*>(
          modView->itemDelegateForColumn(kConflictColumn))) {
    return;
  }
  auto* base = qobject_cast<QStyledItemDelegate*>(
      modView->itemDelegateForColumn(kConflictColumn));
  if (!base) return;
  auto* delegate =
      new NscConflictWhitelistDelegate(base, organizer, modView);
  delegate->recompute();
  modView->setItemDelegateForColumn(kConflictColumn, delegate);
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
      delegate->recompute();
      v->viewport()->update();
    }
    break;
  }
}
