#ifndef NSC_CONFLICT_DELEGATE_H
#define NSC_CONFLICT_DELEGATE_H

#include <QStyledItemDelegate>

class QAbstractItemView;
class QImage;
class QWidget;

/// NSC/NS4 专用：MO2「冲突」列只保留松散标识(蓝)与覆盖标识(绿+/红-)，
/// 去掉橙色/黄色/灰色闪电与箭头（同名文件冲突标识）。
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
  static void stripConflictMarks(QImage& image);

  QStyledItemDelegate* m_base = nullptr;
};

/// 给 NSC/NS4 实例安装冲突列过滤委托；幂等。
void installNscConflictDelegate(QAbstractItemView* modView);

#endif  // NSC_CONFLICT_DELEGATE_H
