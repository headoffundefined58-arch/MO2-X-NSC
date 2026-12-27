#ifndef NSC_CONFLICT_DELEGATE_H
#define NSC_CONFLICT_DELEGATE_H

#include <QSet>
#include <QStyledItemDelegate>

class QAbstractItemView;
class QMainWindow;

namespace MOBase {
class IOrganizer;
}

/// NSC/NS4 专用：nsc_mod.json 加入冲突白名单。
/// 完全复用 MO2 原生冲突列委托绘制（不改动任何图标像素），
/// 仅当某个模组的冲突全部来自同名 nsc_mod.json 时隐藏该行冲突标识。
class NscConflictWhitelistDelegate : public QStyledItemDelegate
{
  Q_OBJECT

public:
  NscConflictWhitelistDelegate(QStyledItemDelegate* base,
                               MOBase::IOrganizer* organizer,
                               QObject* parent = nullptr);

  void paint(QPainter* painter, const QStyleOptionViewItem& option,
             const QModelIndex& index) const override;
  QSize sizeHint(const QStyleOptionViewItem& option,
                 const QModelIndex& index) const override;

  void invalidateCache();

private:
  void rebuildCache() const;
  QString resolveInternalName(const QModelIndex& index) const;

  QStyledItemDelegate* m_base = nullptr;
  MOBase::IOrganizer* m_organizer = nullptr;
  mutable bool m_cacheDirty = true;
  mutable QSet<QString> m_suppressed;
};

/// 为 NSC/NS4 实例安装白名单委托；幂等，仅作用于「冲突」列。
void installNscConflictWhitelist(QMainWindow* window,
                                 MOBase::IOrganizer* organizer);

/// 模组列表变更后刷新白名单缓存。
void refreshNscConflictWhitelist(QMainWindow* window,
                                 MOBase::IOrganizer* organizer);

#endif  // NSC_CONFLICT_DELEGATE_H
