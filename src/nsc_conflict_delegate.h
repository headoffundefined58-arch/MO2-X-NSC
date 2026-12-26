#ifndef NSC_CONFLICT_DELEGATE_H
#define NSC_CONFLICT_DELEGATE_H

#include <QStyledItemDelegate>

class QAbstractItemView;
class QImage;
class QWidget;

/// NSC/NS4 专用：MO2「冲突」列移除相同文件冲突的覆盖/被覆盖角标(绿+/红-)，
/// 完整保留 MO2 原版冲突闪电/箭头与松散标识。
class NscConflictDelegate : public QStyledItemDelegate
{
  Q_OBJECT

public:
  explicit NscConflictDelegate(QStyledItemDelegate* base, QObject* parent = nullptr);

  void paint(QPainter* painter, const QStyleOptionViewItem& option,
             const QModelIndex& index) const override;
  QSize sizeHint(const QStyleOptionViewItem& option,
                 const QModelIndex& index) const override;

private:
  static void stripOverwriteMarks(QImage& image);

  QStyledItemDelegate* m_base = nullptr;
};

/// 给 NSC/NS4 实例安装冲突列过滤委托；幂等。
void installNscConflictDelegate(QAbstractItemView* modView);

#endif  // NSC_CONFLICT_DELEGATE_H
