#include "nsc_conflict_delegate.h"

#include <QAbstractItemView>
#include <QColor>
#include <QHeaderView>
#include <QImage>
#include <QPainter>
#include <QPixmap>
#include <QTreeView>

namespace {

// MO2 列顺序：0=模组名称, 1=冲突, 2=优先级...
constexpr int kConflictColumn = 1;

// 橙色/黄色闪电与箭头、灰色冗余闪电：这些是「同名文件冲突」标识，需要去掉。
// 保留绿色 +(覆盖)、红色 -(被覆盖)、蓝色(松散文件)。
bool isSameNameConflictPixel(int r, int g, int b)
{
  // 橙/黄闪电与箭头：暖色（红>=绿、绿>蓝），含半透明抗锯齿残影；
  // 绿色 +(覆盖) 绿>红 且红色 -(被覆盖) 蓝>绿，都不命中。
  if (r > 35 && r >= g - 10 && r > b + 8 && g > b + 2) {
    return true;
  }
  // 灰色冗余闪电：低饱和度中等亮度。
  if (r > 50 && qAbs(r - g) < 28 && qAbs(g - b) < 28) {
    return true;
  }
  return false;
}

}  // namespace

NscConflictDelegate::NscConflictDelegate(QStyledItemDelegate* base,
                                         QObject* parent)
    : QStyledItemDelegate(parent), m_base(base)
{}

void NscConflictDelegate::stripConflictMarks(QImage& image)
{
  for (int y = 0; y < image.height(); ++y) {
    for (int x = 0; x < image.width(); ++x) {
      const QColor c = image.pixelColor(x, y);
      if (c.alpha() == 0) continue;
      if (isSameNameConflictPixel(c.red(), c.green(), c.blue())) {
        image.setPixelColor(x, y, QColor(0, 0, 0, 0));
      }
    }
  }
}

void NscConflictDelegate::paint(QPainter* painter,
                                const QStyleOptionViewItem& option,
                                const QModelIndex& index) const
{
  if (!m_base || option.rect.width() <= 0 || option.rect.height() <= 0) {
    QStyledItemDelegate::paint(painter, option, index);
    return;
  }

  QPixmap pm(option.rect.size());
  pm.fill(Qt::transparent);
  {
    QStyleOptionViewItem opt(option);
    opt.rect.moveTo(0, 0);
    QPainter p(&pm);
    m_base->paint(&p, opt, index);
  }

  QImage img = pm.toImage();
  if (img.format() != QImage::Format_ARGB32) {
    img = img.convertToFormat(QImage::Format_ARGB32);
  }
  stripConflictMarks(img);
  painter->drawPixmap(option.rect.topLeft(), QPixmap::fromImage(img));
}

QSize NscConflictDelegate::sizeHint(const QStyleOptionViewItem& option,
                                    const QModelIndex& index) const
{
  if (m_base) return m_base->sizeHint(option, index);
  return QStyledItemDelegate::sizeHint(option, index);
}

void installNscConflictDelegate(QAbstractItemView* modView)
{
  if (!modView) return;
  QAbstractItemView* view = modView;
  if (qobject_cast<NscConflictDelegate*>(
          view->itemDelegateForColumn(kConflictColumn))) {
    return;
  }
  // 确认该列确实是「冲突」列，避免在非 NSC 布局或列序变化时误改。
  auto* tree = qobject_cast<QTreeView*>(view);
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
  auto* base = qobject_cast<QStyledItemDelegate*>(
      view->itemDelegateForColumn(kConflictColumn));
  if (!base) return;
  view->setItemDelegateForColumn(
      kConflictColumn, new NscConflictDelegate(base, view));
  view->viewport()->update();
}
