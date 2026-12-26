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

// NSC/NS4 实例：只移除「相同文件冲突」图标上的覆盖/被覆盖角标
// （绿色 + / 红色 -），完整保留 MO2 原版冲突闪电/箭头与松散标识的像素质量。
bool isOverwriteMarkPixel(int r, int g, int b)
{
  // 绿色 + 覆盖角标：绿色明显高于红蓝。
  if (g > r + 8 && g > b + 8) {
    return true;
  }
  // 红色 - 被覆盖角标：暗红，红明显高于绿蓝。
  if (r > 90 && g < 100 && b < 110 && r > g + 35) {
    return true;
  }
  return false;
}

}  // namespace

NscConflictDelegate::NscConflictDelegate(QStyledItemDelegate* base,
                                         QObject* parent)
    : QStyledItemDelegate(parent), m_base(base)
{}

void NscConflictDelegate::stripOverwriteMarks(QImage& image)
{
  for (int y = 0; y < image.height(); ++y) {
    for (int x = 0; x < image.width(); ++x) {
      const QColor c = image.pixelColor(x, y);
      if (c.alpha() == 0) continue;
      if (isOverwriteMarkPixel(c.red(), c.green(), c.blue())) {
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
  stripOverwriteMarks(img);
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
