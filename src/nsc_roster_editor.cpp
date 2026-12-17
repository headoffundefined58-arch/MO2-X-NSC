#include "nsc_roster_editor.h"

#include <QApplication>
#include <QColor>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QDrag>
#include <QListWidget>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFont>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QListWidgetItem>
#include <QMimeData>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPalette>
#include <QPen>
#include <QPoint>
#include <QPushButton>
#include <QRect>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QMessageBox>
#include <QSet>

#include <algorithm>

namespace nsc {

static const char* kTemplateIcon = ":/nsc/icons/template_icon.png";

constexpr int kGridX0 = 6, kGridY0 = 6;
constexpr int kGridCW = 92, kGridCH = 78;
constexpr int kGridGapX = 4, kGridGapY = 4;
constexpr int kGridCols = 3, kGridRows = 8;

QFont cjkFontRoster(const QFont& base)
{
  QFont f = base;
  const QStringList fams = QFontDatabase().families();
  for (const QString& c : {QStringLiteral("Microsoft YaHei"), QStringLiteral("微软雅黑"),
                           QStringLiteral("SimSun"), QStringLiteral("SimHei")}) {
    for (const QString& fam : fams) {
      if (fam.contains(c, Qt::CaseInsensitive)) { f.setFamily(fam); return f; }
    }
  }
  return f;
}

// --- DragItem 序列化：from|page|slot|costume|code(hex) ---
QByteArray DragItem::serialize() const
{
  return QByteArray::number(int(from)) + '|' + QByteArray::number(page) + '|' +
         QByteArray::number(slot) + '|' + QByteArray::number(costume) + '|' + code.toHex();
}

DragItem DragItem::deserialize(const QByteArray& d)
{
  DragItem it;
  const QList<QByteArray> p = d.split('|');
  if (p.size() < 5) return it;
  it.from = static_cast<ListKind>(p.at(0).toInt());
  it.page = p.at(1).toInt();
  it.slot = p.at(2).toInt();
  it.costume = p.at(3).toInt();
  it.code = QByteArray::fromHex(p.at(4));
  return it;
}

static QMimeData* mimeFor(const DragItem& it, const QString& codeLabel)
{
  QMimeData* md = new QMimeData;
  md->setText(codeLabel);
  md->setData(QString::fromUtf8(kRosterEntryMime), it.serialize());
  return md;
}

static bool hasEntryMime(const QMimeData* md)
{
  return md && md->hasFormat(QString::fromUtf8(kRosterEntryMime));
}

static DragItem entryFromMime(const QMimeData* md)
{
  return DragItem::deserialize(md ? md->data(QString::fromUtf8(kRosterEntryMime)) : QByteArray());
}

// ---------------------------------------------------------------------------
// AvatarGrid
// ---------------------------------------------------------------------------
AvatarGrid::AvatarGrid(QWidget* parent) : QWidget(parent)
{
  setMouseTracking(true);
  setAcceptDrops(true);  // 占位忍者/占位时装区也要能接收拖回
  setFont(cjkFontRoster(font()));
}

void AvatarGrid::dragEnterEvent(QDragEnterEvent* e)
{
  if (hasEntryMime(e->mimeData())) e->acceptProposedAction();
  else e->ignore();
}

void AvatarGrid::dragMoveEvent(QDragMoveEvent* e)
{
  if (hasEntryMime(e->mimeData())) e->acceptProposedAction();
  else e->ignore();
}

void AvatarGrid::dropEvent(QDropEvent* e)
{
  if (!hasEntryMime(e->mimeData())) return;
  emit itemDropped(entryFromMime(e->mimeData()));
  e->acceptProposedAction();
}

QSize AvatarGrid::sizeHint() const
{
  const int rows = qMax(kGridRows, (m_tiles.size() + kGridCols - 1) / kGridCols);
  return QSize(kGridX0 * 2 + kGridCols * kGridCW + (kGridCols - 1) * kGridGapX,
               kGridY0 + rows * (kGridCH + kGridGapY) - kGridGapY + 26);
}

void AvatarGrid::setTiles(const QVector<AvatarTile>& tiles)
{
  m_tiles = tiles;
  if (m_selected >= m_tiles.size()) m_selected = -1;
  if (m_pressed >= m_tiles.size()) m_pressed = -1;
  updateGeometry();
  update();
}

void AvatarGrid::setSelected(int index)
{
  if (index < 0 || index >= m_tiles.size()) index = -1;
  if (m_selected == index) return;
  m_selected = index;
  update();
}

int AvatarGrid::tileAt(const QPoint& pos, int& index) const
{
  const int col = (pos.x() - kGridX0) / (kGridCW + kGridGapX);
  const int row = (pos.y() - kGridY0) / (kGridCH + kGridGapY);
  if (col < 0 || col >= kGridCols || row < 0) return false;
  const int x = pos.x() - kGridX0 - col * (kGridCW + kGridGapX);
  const int y = pos.y() - kGridY0 - row * (kGridCH + kGridGapY);
  if (x < 0 || x > kGridCW || y < 0 || y > kGridCH) return false;
  const int idx = row * kGridCols + col;
  if (idx < 0 || idx >= m_tiles.size()) return false;
  index = idx;
  return true;
}

void AvatarGrid::mousePressEvent(QMouseEvent* e)
{
  const QPoint pos = e->position().toPoint();
  int idx = -1;
  if (tileAt(pos, idx)) {
    m_pressed = idx;
    m_pressPos = pos;
    setSelected(idx);
  } else {
    m_pressed = -1;
    setSelected(-1);
  }
  emit clicked(m_selected);
}

void AvatarGrid::mouseMoveEvent(QMouseEvent* e)
{
  if (m_pressed < 0 || m_pressed >= m_tiles.size()) return;
  if ((e->position().toPoint() - m_pressPos).manhattanLength() <
      QApplication::startDragDistance())
    return;

  const AvatarTile& t = m_tiles.at(m_pressed);
  QMimeData* md = mimeFor(t.item, t.code);
  QDrag drag(this);
  drag.setMimeData(md);
  QPixmap pm = t.icon;
  if (pm.isNull()) pm = QPixmap(QString::fromUtf8(kTemplateIcon));
  drag.setPixmap(pm.scaled(QSize(64, 64), Qt::KeepAspectRatio, Qt::SmoothTransformation));
  drag.setHotSpot(QPoint(32, 32));
  drag.exec(Qt::CopyAction | Qt::MoveAction);
  m_pressed = -1;
}

void AvatarGrid::paintEvent(QPaintEvent*)
{
  QPainter p(this);
  p.setRenderHint(QPainter::SmoothPixmapTransform, true);
  p.fillRect(rect(), palette().color(QPalette::Window));

  QFont f = font();
  f.setPointSize(9);
  f.setBold(true);
  p.setFont(f);
  QFontMetrics fm(f);

  for (int i = 0; i < m_tiles.size(); ++i) {
    const AvatarTile& t = m_tiles.at(i);
    const int col = i % kGridCols;
    const int row = i / kGridCols;
    const QRect cell(kGridX0 + col * (kGridCW + kGridGapX),
                     kGridY0 + row * (kGridCH + kGridGapY), kGridCW, kGridCH);

    if (!t.icon.isNull())
      p.drawPixmap(cell, t.icon.scaled(cell.size(), Qt::IgnoreAspectRatio,
                                       Qt::SmoothTransformation));
    else
      p.fillRect(cell, QColor(0x18, 0x1C, 0x2B));

    p.setPen(i == m_selected ? QColor(0x5C, 0xC8, 0xFF)
                             : palette().color(QPalette::Mid));
    p.drawRect(cell.adjusted(0, 0, -1, -1));

    QString code = t.code;
    const int badgeW = t.badge.isEmpty() ? 0 : fm.horizontalAdvance(t.badge) + 8;
    while (fm.horizontalAdvance(code) > kGridCW - badgeW - 10 && code.size() > 3)
      code.chop(1);

    const QRect strip(cell.left() + 2, cell.bottom() - 15, kGridCW - 4, 14);
    p.fillRect(strip, QColor(0x00, 0x00, 0x00, 170));
    p.setPen(Qt::white);
    p.drawText(strip, Qt::AlignLeft | Qt::AlignVCenter, code);
    if (!t.badge.isEmpty())
      p.drawText(strip, Qt::AlignRight | Qt::AlignVCenter, t.badge);
  }
}

// ---------------------------------------------------------------------------
// PlaceholderGrid / PlaceholderCostumeGrid
// ---------------------------------------------------------------------------
PlaceholderGrid::PlaceholderGrid(QWidget* parent) : AvatarGrid(parent)
{
  setToolTip(QStringLiteral("拖动忍者到左侧游戏槽位即可分配"));
}

void PlaceholderGrid::setEntries(
    const QList<QPair<RosterEntry, QVector<DragItem>>>& groups,
    const QVector<QPixmap>& icons)
{
  QVector<AvatarTile> tiles;
  tiles.reserve(groups.size());
  for (int i = 0; i < groups.size(); ++i) {
    const RosterEntry& body = groups.at(i).first;
    const QVector<DragItem>& items = groups.at(i).second;
    AvatarTile t;
    t.code = QString::fromUtf8(body.code);
    t.icon = icons.value(i);
    t.item = DragItem{ListKind::Placeholders, body.code, body.page, body.slot, 0};
    if (items.size() > 1) t.badge = QStringLiteral("×%1").arg(items.size());
    tiles.append(t);
  }
  setTiles(tiles);
}

DragItem PlaceholderGrid::itemAt(int index) const
{
  if (index < 0 || index >= m_tiles.size()) return DragItem{};
  return m_tiles.at(index).item;
}

PlaceholderCostumeGrid::PlaceholderCostumeGrid(QWidget* parent) : AvatarGrid(parent)
{
  setToolTip(QStringLiteral("拖动时装到「时装列表」即可追加"));
}

void PlaceholderCostumeGrid::setItems(const QVector<DragItem>& items,
                                      const QVector<QPixmap>& icons)
{
  QVector<AvatarTile> tiles;
  tiles.reserve(items.size());
  for (int i = 0; i < items.size(); ++i) {
    AvatarTile t;
    t.code = QString::fromUtf8(items.at(i).code);
    t.icon = icons.value(i);
    t.item = items.at(i);
    t.item.from = ListKind::PlaceholderCostumes;
    t.badge = QString::number(i + 1);
    tiles.append(t);
  }
  setTiles(tiles);
}

DragItem PlaceholderCostumeGrid::itemAt(int index) const
{
  if (index < 0 || index >= m_tiles.size()) return DragItem{};
  return m_tiles.at(index).item;
}

// ---------------------------------------------------------------------------
// CostumeList
// ---------------------------------------------------------------------------
CostumeList::CostumeList(QWidget* parent) : QListWidget(parent)
{
  setAcceptDrops(true);
  setDragDropMode(QAbstractItemView::DragDrop);
  setFont(cjkFontRoster(font()));
  setToolTip(QStringLiteral("拖入忍者/时装追加为当前格的服装；也可拖出"));
}

void CostumeList::setItems(const QVector<DragItem>& items, const QVector<QPixmap>& icons)
{
  m_items = items;
  clear();
  for (int i = 0; i < items.size(); ++i) {
    QString label = QString::fromUtf8(items.at(i).code);
    auto* item = new QListWidgetItem(label);
    if (i < icons.size() && !icons.at(i).isNull()) {
      item->setIcon(QIcon(icons.at(i).scaled(QSize(36, 36), Qt::KeepAspectRatio,
                                             Qt::SmoothTransformation)));
      item->setSizeHint(QSize(item->sizeHint().width(), 40));
    }
    addItem(item);
  }
}

void CostumeList::startDrag()
{
  const int row = currentRow();
  if (row < 0 || row >= m_items.size()) return;
  DragItem it = m_items.at(row);
  it.from = ListKind::SlotCostumes;
  QMimeData* md = mimeFor(it, QString::fromUtf8(it.code));
  QDrag drag(this);
  drag.setMimeData(md);
  drag.exec(Qt::CopyAction | Qt::MoveAction);
}

void CostumeList::dragEnterEvent(QDragEnterEvent* e)
{
  if (hasEntryMime(e->mimeData())) e->acceptProposedAction();
  else e->ignore();
}

void CostumeList::dragMoveEvent(QDragMoveEvent* e)
{
  if (hasEntryMime(e->mimeData())) e->acceptProposedAction();
  else e->ignore();
}

void CostumeList::dropEvent(QDropEvent* e)
{
  if (!hasEntryMime(e->mimeData())) return;
  emit itemDropped(entryFromMime(e->mimeData()));
  e->acceptProposedAction();
}

// QListWidget 拖拽起点：覆盖 mouseMoveEvent 触发 startDrag。
void CostumeList::mouseMoveEvent(QMouseEvent* e)
{
  QListWidget::mouseMoveEvent(e);
  if (e->buttons() & Qt::LeftButton) startDrag();
}

// ---------------------------------------------------------------------------
// GameSlots
// ---------------------------------------------------------------------------
GameSlots::GameSlots(QWidget* parent) : QWidget(parent)
{
  setAcceptDrops(true);
  setMouseTracking(true);
  setMinimumSize(300, 684);
  setFont(cjkFontRoster(font()));
}

void GameSlots::setCells(const QVector<Cell>& cells, int page)
{
  m_cells = cells;
  m_page = page;
  updateGeometry();
  update();
}

QSize GameSlots::sizeHint() const
{
  return QSize(kGridX0 * 2 + kGridCols * kGridCW + (kGridCols - 1) * kGridGapX,
               kGridY0 + kGridRows * (kGridCH + kGridGapY) - kGridGapY + 26);
}

bool GameSlots::cellAt(const QPoint& pos, int& slot) const
{
  const int col = (pos.x() - kGridX0) / (kGridCW + kGridGapX);
  const int row = (pos.y() - kGridY0) / (kGridCH + kGridGapY);
  if (col < 0 || col >= kGridCols || row < 0 || row >= kGridRows) return false;
  const int x = pos.x() - kGridX0 - col * (kGridCW + kGridGapX);
  const int y = pos.y() - kGridY0 - row * (kGridCH + kGridGapY);
  if (x < 0 || x > kGridCW || y < 0 || y > kGridCH) return false;
  slot = row * kGridCols + col + 1;
  return slot >= 1 && slot <= 24;
}

void GameSlots::mousePressEvent(QMouseEvent* e)
{
  int slot = -1;
  if (cellAt(e->position().toPoint(), slot)) {
    m_pressedSlot = slot;
    m_pressPos = e->position().toPoint();
    emit slotClicked(slot);
  } else {
    m_pressedSlot = -1;
  }
}

void GameSlots::mouseMoveEvent(QMouseEvent* e)
{
  if (m_pressedSlot < 0 || m_pressedSlot >= m_cells.size()) return;
  if ((e->position().toPoint() - m_pressPos).manhattanLength() <
      QApplication::startDragDistance())
    return;
  const Cell& c = m_cells.at(m_pressedSlot);
  if (c.items.isEmpty()) return;
  DragItem it = c.items.first();  // 本体拖出（同列重排/跨列转换）
  it.from = ListKind::GameSlots;
  QMimeData* md = mimeFor(it, QString::fromUtf8(it.code));
  QDrag drag(this);
  drag.setMimeData(md);
  drag.exec(Qt::CopyAction | Qt::MoveAction);
  m_pressedSlot = -1;
}

void GameSlots::mouseDoubleClickEvent(QMouseEvent* e)
{
  int slot = -1;
  if (cellAt(e->position().toPoint(), slot)) emit slotCleared(slot);
}

void GameSlots::dragEnterEvent(QDragEnterEvent* e)
{
  if (hasEntryMime(e->mimeData())) e->acceptProposedAction();
  else e->ignore();
}

void GameSlots::dragMoveEvent(QDragMoveEvent* e)
{
  int slot = -1;
  if (hasEntryMime(e->mimeData()) && cellAt(e->position().toPoint(), slot))
    e->acceptProposedAction();
  else e->ignore();
}

void GameSlots::dropEvent(QDropEvent* e)
{
  int slot = -1;
  if (!cellAt(e->position().toPoint(), slot) || !hasEntryMime(e->mimeData())) return;
  emit itemDropped(slot, entryFromMime(e->mimeData()));
  e->acceptProposedAction();
}

void GameSlots::paintEvent(QPaintEvent*)
{
  QPainter p(this);
  p.setRenderHint(QPainter::SmoothPixmapTransform, true);
  p.fillRect(rect(), palette().color(QPalette::Window));
  const int last = qMin(m_cells.size() - 1, 24);

  for (int slot = 1; slot <= last; ++slot) {
    const int col = (slot - 1) % kGridCols;
    const int row = (slot - 1) / kGridCols;
    const QRect cell(kGridX0 + col * (kGridCW + kGridGapX),
                     kGridY0 + row * (kGridCH + kGridGapY), kGridCW, kGridCH);
    const Cell& c = m_cells.at(slot);

    if (!c.icons.isEmpty() && !c.icons.first().isNull()) {
      p.drawPixmap(cell, c.icons.first().scaled(cell.size(), Qt::IgnoreAspectRatio,
                                               Qt::SmoothTransformation));
    } else {
      p.fillRect(cell, QColor(0x18, 0x1C, 0x2B));
    }
    p.setPen(c.isAdd ? QColor(0x5C, 0xC8, 0xFF) : palette().color(QPalette::Mid));
    p.drawRect(cell.adjusted(0, 0, -1, -1));

    QFont f = font();
    f.setPointSize(9);
    f.setBold(true);
    p.setFont(f);
    QFontMetrics fm(f);
    if (!c.items.isEmpty()) {
      QString code = QString::fromUtf8(c.items.first().code);
      while (fm.horizontalAdvance(code) > kGridCW - 34 && code.size() > 3)
        code.chop(1);
      const QRect strip(cell.left() + 2, cell.bottom() - 15, kGridCW - 4, 14);
      p.fillRect(strip, QColor(0x00, 0x00, 0x00, 170));
      p.setPen(Qt::white);
      p.drawText(strip, Qt::AlignLeft | Qt::AlignVCenter, code);
      p.drawText(strip, Qt::AlignRight | Qt::AlignVCenter, QString::number(slot));
    }
  }
}

// ---------------------------------------------------------------------------
// NscRosterEditor — 忠实移植原版 CharacterRosterEditorViewModel
// ---------------------------------------------------------------------------
NscRosterEditor::NscRosterEditor(const QString& basePath, const QString& modsPath,
                                 const QString& modlistFile, const QString& game,
                                 QWidget* parent)
    : QDialog(parent), m_basePath(basePath), m_modsPath(modsPath),
      m_modlistFile(modlistFile), m_game(game)
{
  setWindowTitle(QStringLiteral("Character Roster Editor  [%1]").arg(game));
  setModal(false);
  resize(1320, 940);
  setFont(cjkFontRoster(font()));

  auto* root = new QVBoxLayout(this);
  auto* columns = new QHBoxLayout();
  m_slots = new GameSlots();
  m_slotCostumes = new CostumeList();
  m_placeholders = new PlaceholderGrid();
  m_placeholderCostumes = new PlaceholderCostumeGrid();
  m_slotCostumes->setFont(cjkFontRoster(font()));
  m_slotCostumes->setMinimumWidth(220);
  m_placeholders->setMinimumWidth(300);
  m_placeholderCostumes->setMinimumWidth(300);

  auto addColumn = [&](QWidget* w, const QString& title) {
    auto* box = new QVBoxLayout();
    auto* label = new QLabel(title);
    label->setFont(cjkFontRoster(font()));
    box->addWidget(label);
    box->addWidget(w, 1);
    columns->addLayout(box, 1);
  };
  addColumn(m_slots, QStringLiteral("游戏槽位"));
  addColumn(m_slotCostumes, QStringLiteral("时装列表"));
  addColumn(m_placeholders, QStringLiteral("占位忍者"));
  addColumn(m_placeholderCostumes, QStringLiteral("占位时装"));
  root->addLayout(columns, 1);

  auto* pageRow = new QHBoxLayout();
  pageRow->addStretch(1);
  auto* pageLabel = new QLabel(QStringLiteral("页码"));
  pageLabel->setFont(cjkFontRoster(font()));
  pageRow->addWidget(pageLabel);
  m_pageSpin = new QSpinBox();
  m_pageSpin->setFont(cjkFontRoster(font()));
  m_pageSpin->setFixedWidth(90);
  m_pageSpin->setRange(0, 65565);
  pageRow->addWidget(m_pageSpin);
  pageRow->addStretch(1);
  root->addLayout(pageRow);

  auto* buttons = new QHBoxLayout();
  auto* restoreBtn = new QPushButton(QStringLiteral("还原点"));
  auto* initialBtn = new QPushButton(QStringLiteral("还原初始表"));
  auto* bindBtn = new QPushButton(QStringLiteral("招式绑时装"));
  auto* saveBtn = new QPushButton(QStringLiteral("保存分配"));
  restoreBtn->setFont(cjkFontRoster(font()));
  initialBtn->setFont(cjkFontRoster(font()));
  bindBtn->setFont(cjkFontRoster(font()));
  saveBtn->setFont(cjkFontRoster(font()));
  buttons->addWidget(restoreBtn, 1);
  buttons->addWidget(initialBtn, 1);
  buttons->addWidget(bindBtn, 1);
  buttons->addWidget(saveBtn, 1);
  root->addLayout(buttons);

  connect(m_pageSpin, QOverload<int>::of(&QSpinBox::valueChanged),
          this, &NscRosterEditor::onPageChanged);
  connect(m_slots, &GameSlots::slotClicked, this, &NscRosterEditor::onSlotClicked);
  connect(m_slots, &GameSlots::slotCleared, this, &NscRosterEditor::onSlotCleared);
  connect(m_slots, &GameSlots::itemDropped, this, &NscRosterEditor::onGameSlotDrop);
  connect(m_slotCostumes, &CostumeList::itemDropped, this, &NscRosterEditor::onSlotCostumeDrop);
  connect(m_placeholders, &PlaceholderGrid::clicked, this, &NscRosterEditor::onPlaceholderClicked);
  connect(m_placeholders, &AvatarGrid::itemDropped, this, &NscRosterEditor::onPlaceholderDrop);
  connect(m_placeholderCostumes, &AvatarGrid::itemDropped,
          this, &NscRosterEditor::onPlaceholderCostumeDrop);
  connect(m_placeholderCostumes, &PlaceholderCostumeGrid::clicked,
          this, [this](int) { /* 占位时装点击不改选中角色 */ });
  connect(restoreBtn, &QPushButton::clicked, this, &NscRosterEditor::restoreRoster);
  connect(initialBtn, &QPushButton::clicked, this, &NscRosterEditor::restoreInitialTable);
  connect(bindBtn, &QPushButton::clicked, this, &NscRosterEditor::openMovesetBinder);
  connect(saveBtn, &QPushButton::clicked, this, &NscRosterEditor::save);

  m_iconSource = new IconSource::IconSource(m_modsPath);

  loadFullList();
  rebuild();
}

// --- 原版派生列表 ---
QList<int> NscRosterEditor::gameRowIndices(int page) const
{
  QList<int> out;
  for (int i = 0; i < m_fullList.size(); ++i) {
    const auto& r = m_fullList.at(i);
    if (r.page == page && r.costume == 0) out.append(i);
  }
  return out;
}

QList<int> NscRosterEditor::placeholderIndices() const
{
  QList<int> out;
  // 原版按整条记录去重：同一 code 可能在不同 slot 各占一个占位角色，
  // 只按 code 去重会把它们错误折叠成一个。
  QSet<QByteArray> seen;
  for (int i = 0; i < m_fullList.size(); ++i) {
    const auto& r = m_fullList.at(i);
    if (r.page < 0 && r.costume == 0 && r.slot >= 1) {
      const QByteArray key = r.code.toLower() + ':' + QByteArray::number(r.slot);
      if (seen.contains(key)) continue;
      seen.insert(key);
      out.append(i);
    }
  }
  return out;
}

QList<int> NscRosterEditor::slotCostumeIndices(int page, int slot) const
{
  QList<int> out;
  for (int i = 0; i < m_fullList.size(); ++i) {
    const auto& r = m_fullList.at(i);
    if (r.page == page && r.slot == slot && r.costume != 0) out.append(i);
  }
  return out;
}

QList<int> NscRosterEditor::placeholderCostumeIndices(int slot) const
{
  QList<int> out;
  for (int i = 0; i < m_fullList.size(); ++i) {
    const auto& r = m_fullList.at(i);
    if (r.page < 0 && r.slot == slot && r.costume != 0) out.append(i);
  }
  return out;
}

int NscRosterEditor::findIndex(int page, int slot, int costume) const
{
  for (int i = 0; i < m_fullList.size(); ++i) {
    const auto& r = m_fullList.at(i);
    if (r.page == page && r.slot == slot && r.costume == costume) return i;
  }
  return -1;
}

int NscRosterEditor::freeSlotOnPage(int page) const
{
  QSet<int> used;
  for (const auto& r : m_fullList) {
    if (r.page == page && r.costume == 0 && r.slot >= 1) used.insert(r.slot);
  }
  for (int i = 1; i <= 24; ++i) if (!used.contains(i)) return i;
  return 1;
}

int NscRosterEditor::lastSlotOnPage(int page) const
{
  int mx = 0;
  for (const auto& r : m_fullList) {
    if (r.page == page && r.slot > mx) mx = r.slot;
  }
  return mx > 0 ? mx : 1;
}

// --- 原版 ReplaceSlots ---
void NscRosterEditor::replaceSlots(int sourcePage, int sourceSlot,
                                   int targetPage, int targetSlot)
{
  if (sourcePage == targetPage && targetSlot != -1 && targetSlot != sourceSlot) {
    // 同页重排：交换两个 slot 的所有记录（含服装）。
    for (auto& r : m_fullList) {
      if (r.page == sourcePage && r.slot == sourceSlot) r.slot = -1000;
      else if (r.page == targetPage && r.slot == targetSlot) r.slot = -2000;
    }
    for (auto& r : m_fullList) {
      if (r.page == sourcePage && r.slot == -1000) r.slot = targetSlot;
      else if (r.page == targetPage && r.slot == -2000) r.slot = sourceSlot;
    }
  } else {
    // 跨页/跨区：把整组移到 targetPage 的空闲 slot；若目标是有效 slot 则转为服装。
    const int freeSlot = freeSlotOnPage(targetPage);
    int dstSlot = freeSlot;
    int dstCostume = 0;
    if (targetPage >= 0 && targetSlot > 0) {
      dstSlot = targetSlot;
      int maxCostume = 0;
      for (const auto& r : m_fullList)
        if (r.page == targetPage && r.slot == targetSlot && r.costume > maxCostume)
          maxCostume = r.costume;
      dstCostume = maxCostume + 1;
    }
    bool first = true;
    for (auto& r : m_fullList) {
      if (r.page == sourcePage && r.slot == sourceSlot) {
        if (first) { r.page = targetPage; r.slot = dstSlot; r.costume = dstCostume; first = false; }
        else { r.page = targetPage; r.slot = dstSlot; /* 其余保留各自 costume */ }
      }
    }
    // 压缩源页后续 slot。
    for (auto& r : m_fullList)
      if (r.page == sourcePage && r.slot > sourceSlot && r.costume == 0) --r.slot;
  }
  std::stable_sort(m_fullList.begin(), m_fullList.end(),
                   [](const RosterEntry& a, const RosterEntry& b) {
                     if (a.page != b.page) return a.page < b.page;
                     if (a.slot != b.slot) return a.slot < b.slot;
                     return a.costume < b.costume;
                   });
}

// --- 原版 MoveOnlyBaseCostume：整组移到目标页的空闲 slot ---
void NscRosterEditor::moveOnlyBaseCostume(int sourcePage, int sourceSlot, int targetPage)
{
  const int freeSlot = freeSlotOnPage(targetPage);
  for (auto& r : m_fullList)
    if (r.page == sourcePage && r.slot == sourceSlot) { r.page = targetPage; r.slot = freeSlot; }
  for (auto& r : m_fullList)
    if (r.page == sourcePage && r.slot > sourceSlot) --r.slot;
  std::stable_sort(m_fullList.begin(), m_fullList.end(),
                   [](const RosterEntry& a, const RosterEntry& b) {
                     if (a.page != b.page) return a.page < b.page;
                     if (a.slot != b.slot) return a.slot < b.slot;
                     return a.costume < b.costume;
                   });
}

// --- 原版 ConvertCostumeToSlot：把某服装提成独立槽 ---
void NscRosterEditor::convertCostumeToSlot(int page, int slot, int costume, int targetPage)
{
  for (auto& r : m_fullList) {
    if (r.page == page && r.slot == slot && r.costume == costume) {
      r.page = targetPage;
      r.slot = freeSlotOnPage(targetPage);
      r.costume = 0;
      break;
    }
  }
  std::stable_sort(m_fullList.begin(), m_fullList.end(),
                   [](const RosterEntry& a, const RosterEntry& b) {
                     if (a.page != b.page) return a.page < b.page;
                     if (a.slot != b.slot) return a.slot < b.slot;
                     return a.costume < b.costume;
                   });
}

// --- 原版 SwapCostumeIndices ---
void NscRosterEditor::swapCostumeIndices(int page, int slot, int c1, int c2)
{
  if (c1 == c2) return;
  for (auto& r : m_fullList) {
    if (r.page == page && r.slot == slot) {
      if (r.costume == c1) r.costume = -999;
      else if (r.costume == c2) r.costume = c1;
    }
  }
  for (auto& r : m_fullList)
    if (r.page == page && r.slot == slot && r.costume == -999) r.costume = c2;
  std::stable_sort(m_fullList.begin(), m_fullList.end(),
                   [](const RosterEntry& a, const RosterEntry& b) {
                     if (a.page != b.page) return a.page < b.page;
                     if (a.slot != b.slot) return a.slot < b.slot;
                     return a.costume < b.costume;
                   });
}

// --- LoadModList：读基准表整表 + 合并各 mod 的 CSP 碎片到占位区 ---
void NscRosterEditor::loadFullList()
{
  m_fullList.clear();
  m_meta.clear();

  QString err;
  QList<Roster::VanillaRow> rows = Roster::readBaseTable(m_basePath, m_game, &err);
  if (rows.isEmpty()) rows = Roster::vanillaRows(m_game);
  for (const auto& r : rows) m_fullList.append(RosterEntry{r.code, r.page, r.slot, r.costume});

  // 基准表已有 code 集合。
  QSet<QByteArray> known;
  for (const auto& r : m_fullList) known.insert(r.code.toLower());

  const QList<Roster::Entry> adds = Roster::listAddEntries(m_modsPath, m_modlistFile, m_game);
  for (const auto& e : adds) {
    const QByteArray key = e.code.toLower();
    EntryMeta& meta = m_meta[key];
    if (meta.modDir.isEmpty()) {
      meta.modDir = e.modDir;
      meta.iniPath = e.iniPath;
      // 头像优先级：画廊 cache 的 mod_icon.png（用户指定来源）→ 模组 charicon 兜底。
      if (!e.modIcon.isEmpty()) {
        QPixmap pm(e.modIcon);
        if (!pm.isNull()) meta.icon = pm;
      }
      if (meta.icon.isNull() && m_iconSource && !e.modDir.isEmpty()) {
        const QByteArray png = m_iconSource->iconPng(e.modDir, e.code);
        if (!png.isEmpty()) meta.icon.loadFromData(png, "PNG");
      }
    }
    if (known.contains(key)) continue;  // 已在基准表：保留其现有坐标
    RosterEntry ne;
    ne.code = e.code;
    // 作者在 character_config.ini / model_config.ini 写好的 Page/Slot/Costume
    // 是权威；只有完全没写分配时才落到占位区，绝不自作主张重新分配。
    if (e.page >= 0 && e.slot >= 1) {
      ne.page = e.page;
      ne.slot = e.slot;
      ne.costume = e.costume >= 0 ? e.costume : 0;
    } else {
      ne.page = -1;
      ne.slot = freeSlotOnPage(-1) + m_meta.size();
      ne.costume = e.costume >= 0 ? e.costume : 0;
    }
    m_fullList.append(ne);
    known.insert(key);
  }

  std::stable_sort(m_fullList.begin(), m_fullList.end(),
                   [](const RosterEntry& a, const RosterEntry& b) {
                     if (a.page != b.page) return a.page < b.page;
                     if (a.slot != b.slot) return a.slot < b.slot;
                     return a.costume < b.costume;
                   });
}

QPixmap NscRosterEditor::iconFor(const RosterEntry& e) const
{
  const QString c = QString::fromUtf8(e.code).trimmed();
  QPixmap pm(QStringLiteral(":/nsc/icons/") + c + QStringLiteral(".png"));
  if (!pm.isNull()) return pm;
  if (c.size() > 2) {
    const QString b = c.left(c.size() - 2);
    for (const QString& n : {b + QStringLiteral("00.png"), c.left(4) + QStringLiteral("00.png")}) {
      QPixmap p2(QStringLiteral(":/nsc/icons/") + n);
      if (!p2.isNull()) return p2;
    }
  }
  return QPixmap(QString::fromUtf8(kTemplateIcon));
}

QPixmap NscRosterEditor::iconForMod(const RosterEntry& e) const
{
  const QByteArray key = e.code.toLower();
  QPixmap pm = iconFor(e);
  const auto it = m_meta.constFind(key);
  if (it != m_meta.constEnd() && !it.value().icon.isNull())
    pm = it.value().icon;  // 模组真实头像（charicon XFBIN 提取）
  return pm;
}

DragItem NscRosterEditor::dragItemFor(int index, ListKind from) const
{
  const RosterEntry& r = m_fullList.at(index);
  return DragItem{from, r.code, r.page, r.slot, r.costume};
}

void NscRosterEditor::rebuild()
{
  rebuildSlots();
  rebuildSlotCostumes();
  rebuildPlaceholders();
  rebuildPlaceholderCostumes();
}

void NscRosterEditor::rebuildSlots()
{
  QVector<GameSlots::Cell> cells(25);
  for (const int idx : gameRowIndices(m_currentPage)) {
    const RosterEntry& body = m_fullList.at(idx);
    GameSlots::Cell& cell = cells[body.slot];
    cell.items.append(dragItemFor(idx, ListKind::GameSlots));
    cell.icons.append(iconForMod(body));
    for (const int ci : slotCostumeIndices(m_currentPage, body.slot)) {
      cell.items.append(dragItemFor(ci, ListKind::SlotCostumes));
      cell.icons.append(iconForMod(m_fullList.at(ci)));
    }
    cell.isAdd = m_meta.contains(body.code.toLower());
  }
  m_slots->setCells(cells, m_currentPage);
}

void NscRosterEditor::rebuildSlotCostumes()
{
  QVector<DragItem> items;
  QVector<QPixmap> icons;
  if (m_selectedSlot >= 1 && m_selectedSlot <= 24) {
    for (const int idx : slotCostumeIndices(m_currentPage, m_selectedSlot)) {
      items.append(dragItemFor(idx, ListKind::SlotCostumes));
      icons.append(iconForMod(m_fullList.at(idx)));
    }
  }
  m_slotCostumes->setItems(items, icons);
}

void NscRosterEditor::rebuildPlaceholders()
{
  QList<QPair<RosterEntry, QVector<DragItem>>> groups;
  QVector<QPixmap> icons;
  for (const int idx : placeholderIndices()) {
    const RosterEntry& body = m_fullList.at(idx);
    QVector<DragItem> items;
    items.append(dragItemFor(idx, ListKind::Placeholders));
    for (const int ci : placeholderCostumeIndices(body.slot))
      items.append(dragItemFor(ci, ListKind::PlaceholderCostumes));
    groups.append(qMakePair(body, items));
    icons.append(iconForMod(body));
  }
  m_placeholders->setEntries(groups, icons);
  m_placeholders->setSelected(m_selectedPhIndex);
}

void NscRosterEditor::rebuildPlaceholderCostumes()
{
  QVector<DragItem> items;
  QVector<QPixmap> icons;
  if (m_selectedPhSlot >= 1) {
    for (const int idx : placeholderCostumeIndices(m_selectedPhSlot)) {
      items.append(dragItemFor(idx, ListKind::PlaceholderCostumes));
      icons.append(iconForMod(m_fullList.at(idx)));
    }
  }
  m_placeholderCostumes->setItems(items, icons);
}

// --- 交互槽 ---
void NscRosterEditor::onPageChanged(int page)
{
  m_currentPage = page;
  m_selectedSlot = 1;
  rebuildSlots();
  rebuildSlotCostumes();
}

void NscRosterEditor::onSlotClicked(int slot)
{
  m_selectedSlot = slot;
  rebuildSlotCostumes();
}

void NscRosterEditor::onSlotCleared(int slot)
{
  // 双击清空：整组移到占位区（等价 MoveOnlyBaseCostume(page, slot, -1)）。
  for (int i = 0; i < m_fullList.size(); ++i) {
    if (m_fullList.at(i).page == m_currentPage && m_fullList.at(i).slot == slot)
      moveOnlyBaseCostume(m_currentPage, slot, -1);
  }
  rebuild();
}

void NscRosterEditor::onPlaceholderClicked(int index)
{
  m_selectedPhIndex = index;
  const auto idxs = placeholderIndices();
  if (index >= 0 && index < idxs.size())
    m_selectedPhSlot = m_fullList.at(idxs.at(index)).slot;
  rebuildPlaceholderCostumes();
}

// 原版 LBoxSort_OnDrop 的完整 16 分支，按 (from, target) 分派。
void NscRosterEditor::onGameSlotDrop(int slot, DragItem item)
{
  const int page = m_currentPage;
  const int sPage = item.page, sSlot = item.slot;

  switch (item.from) {
    case ListKind::GameSlots:
      replaceSlots(page, sSlot, page, slot);  // 同列重排
      break;
    case ListKind::Placeholders:
      moveOnlyBaseCostume(sPage, sSlot, page);  // 占位忍者 -> 游戏槽（替代/新增由编译器定）
      break;
    case ListKind::SlotCostumes:
      convertCostumeToSlot(sPage, sSlot, item.costume, page);  // 服装提成槽
      break;
    case ListKind::PlaceholderCostumes:
      convertCostumeToSlot(sPage, sSlot, item.costume, page);
      break;
  }
  m_selectedSlot = slot;
  rebuild();
}

void NscRosterEditor::onSlotCostumeDrop(DragItem item)
{
  const int page = m_currentPage;
  const int slot = m_selectedSlot;
  switch (item.from) {
    case ListKind::GameSlots:
      replaceSlots(page, item.slot, page, slot);  // 忍者转成该槽服装
      break;
    case ListKind::Placeholders:
      replaceSlots(item.page, item.slot, page, slot);
      break;
    case ListKind::SlotCostumes:
    case ListKind::PlaceholderCostumes: {
      // 服装 -> 目标槽的 max+1 服装
      int maxC = 0;
      for (const auto& r : m_fullList)
        if (r.page == page && r.slot == slot && r.costume > maxC) maxC = r.costume;
      for (auto& r : m_fullList)
        if (r.page == item.page && r.slot == item.slot && r.costume == item.costume) {
          r.page = page; r.slot = slot; r.costume = maxC + 1; break;
        }
      break;
    }
  }
  rebuild();
}

void NscRosterEditor::onPlaceholderDrop(DragItem item)
{
  switch (item.from) {
    case ListKind::GameSlots:
      moveOnlyBaseCostume(item.page, item.slot, -1);  // 游戏槽 -> 占位区
      break;
    case ListKind::Placeholders:
      replaceSlots(item.page, item.slot, -1, -1);  // 占位同列重排
      break;
    case ListKind::SlotCostumes:
    case ListKind::PlaceholderCostumes:
      convertCostumeToSlot(item.page, item.slot, item.costume, -1);  // 服装提成占位槽
      break;
  }
  rebuild();
}

void NscRosterEditor::onPlaceholderCostumeDrop(DragItem item)
{
  // 占位时装区 = 当前选中占位忍者(m_selectedPhSlot)的服装子视图。
  // 拖回这里 = 把记录挂回该占位忍者，作为它的下一件服装。
  if (m_selectedPhSlot < 1) {
    onPlaceholderDrop(item);  // 未选中占位忍者：退化为占位忍者区处理
    return;
  }
  int maxC = -1;
  for (const auto& r : m_fullList)
    if (r.page < 0 && r.slot == m_selectedPhSlot && r.costume > maxC) maxC = r.costume;
  const int newCostume = maxC + 1;
  for (auto& r : m_fullList) {
    if (r.page == item.page && r.slot == item.slot && r.costume == item.costume) {
      r.page = -1;
      r.slot = m_selectedPhSlot;
      r.costume = newCostume;
      break;
    }
  }
  rebuild();
}

// --- SaveRoster：按 CSP_code 写回各 mod ini + 整表 SaveFileAs ---
void NscRosterEditor::save()
{
  QStringList errs;
  const QList<Roster::Entry> adds = Roster::listAddEntries(m_modsPath, m_modlistFile, m_game);

  QMap<QString, QList<QPair<QByteArray, Roster::Assign>>> byIni;
  for (const auto& e : adds) {
    if (e.iniPath.isEmpty()) continue;
    const QByteArray key = e.code.toLower();
    const int idx = findIndex(-9999, -9999, -9999);  // 占位：按 code 直接查
    Q_UNUSED(idx);
    // 按 code 在 fullList 里找当前坐标。
    for (const auto& r : m_fullList) {
      if (r.code.toLower() != key) continue;
      Roster::Assign a;
      a.page = r.page;
      a.slot = r.slot;
      a.costume = r.costume;
      byIni[e.iniPath].append(qMakePair(e.code, a));
      break;
    }
  }
  for (auto it = byIni.constBegin(); it != byIni.constEnd(); ++it) {
    QString err;
    if (!Roster::writeAssignments(it.key(), it.value(), m_game, &err)) errs.append(err);
  }

  // 整表写回基准表：只写已分配到真实页(page>=0)的记录。
  // 占位区(page=-1)是编辑器临时区，绝不能写回——P7 曾被占位记录污染成空位。
  {
    QList<Roster::VanillaRow> out;
    for (const auto& r : m_fullList) {
      if (r.page < 0 || r.slot < 1) continue;
      out.append(Roster::VanillaRow{r.code, r.page, r.slot, r.costume});
    }
    QString err;
    if (!Roster::writeBaseTable(m_basePath, m_game, out, &err)) errs.append(err);
  }

  if (!errs.isEmpty()) {
    QMessageBox::warning(this, QStringLiteral("保存失败"), errs.join(QLatin1Char('\n')));
    return;
  }
  QMessageBox::information(this, QStringLiteral("已保存"), QStringLiteral("名单已保存。"));
}

// --- 还原初始表：把 ADD 归属恢复成模组作者预设（CSP 碎片原始坐标）---
void NscRosterEditor::restoreInitialTable()
{
  const auto ans = QMessageBox::question(
      this, QStringLiteral("还原初始表"),
      QStringLiteral("将所有 ADD 恢复到模组作者预设的初始位置？\n当前手动分配会被覆盖。"),
      QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
  if (ans != QMessageBox::Yes) return;

  QStringList errs;
  const int n = Roster::restoreInitialTable(m_basePath, m_modsPath, m_modlistFile, m_game, &errs);
  if (!errs.isEmpty())
    QMessageBox::warning(this, QStringLiteral("还原失败"), errs.join(QLatin1Char('\n')));
  else
    QMessageBox::information(this, QStringLiteral("已还原"),
                             QStringLiteral("已恢复 %1 个模组的作者预设归属。").arg(n));

  m_pageSpin->setValue(0);
  loadFullList();
  rebuild();
}

// --- RestoreRoster：vanilla 覆盖 + 所有 mod EnableRosterChange=false ---
void NscRosterEditor::restoreRoster()
{
  const auto ans = QMessageBox::question(
      this, QStringLiteral("还原点"), QStringLiteral("确定还原名单？"),
      QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
  if (ans != QMessageBox::Yes) return;

  QStringList errs;
  QString err;
  if (!Roster::restoreBaseTable(m_basePath, m_game, &err)) errs.append(err);
  const QList<Roster::Entry> adds = Roster::listAddEntries(m_modsPath, m_modlistFile, m_game);
  QSet<QString> inis;
  for (const auto& e : adds) if (!e.iniPath.isEmpty()) inis.insert(e.iniPath);
  for (const QString& ini : inis)
    if (!Roster::clearAssignments(ini, &err)) errs.append(err);

  if (!errs.isEmpty())
    QMessageBox::warning(this, QStringLiteral("还原失败"), errs.join(QLatin1Char('\n')));
  else
    QMessageBox::information(this, QStringLiteral("已还原"), QStringLiteral("名单已还原。"));

  m_pageSpin->setValue(0);
  loadFullList();
  rebuild();
}

// --- 招式绑时装：源 ADD 招式包 -> 原版角色时装（可多选） ---
void NscRosterEditor::openMovesetBinder()
{
  // 1) 源：当前启用的 ADD 招式包（有 PSP 碎片的模组）
  const QList<Roster::Entry> adds = Roster::listAddEntries(m_modsPath, m_modlistFile, m_game);
  QMap<QByteArray, QString> sourceByCode;  // characode -> 显示名
  for (const Roster::Entry& e : adds) {
    if (e.code.isEmpty()) continue;
    const QByteArray base = e.code.split('_').first();
    if (!sourceByCode.contains(base))
      sourceByCode.insert(base, QString::fromUtf8(base));
  }
  // 也从模组名补充（nsc_mod.json 名字）
  QStringList sourceNames;
  for (auto it = sourceByCode.constBegin(); it != sourceByCode.constEnd(); ++it)
    sourceNames.append(it.value());

  if (sourceNames.isEmpty()) {
    QMessageBox::information(this, QStringLiteral("招式绑时装"),
                             QStringLiteral("当前没有启用的 ADD 招式包。"));
    return;
  }

  // 2) 目标：原版角色 + 时装槽
  QString err;
  const QList<Roster::CostumeTarget> targets =
      Roster::listCostumeTargets(m_basePath, m_game, &err);
  if (targets.isEmpty()) {
    QMessageBox::warning(this, QStringLiteral("招式绑时装"),
                         QStringLiteral("无法枚举原版角色: ") + err);
    return;
  }

  // 3) 对话框
  QDialog dlg(this);
  dlg.setWindowTitle(QStringLiteral("招式绑时装 — ADD 招式包 → 原版角色时装"));
  dlg.setFont(cjkFontRoster(font()));
  auto* lay = new QVBoxLayout(&dlg);
  lay->addWidget(new QLabel(QStringLiteral("① 选择源招式包（ADD 忍者）：")));
  auto* srcList = new QListWidget(&dlg);
  for (auto sit = sourceByCode.constBegin(); sit != sourceByCode.constEnd(); ++sit) {
    auto* item = new QListWidgetItem(sit.value());
    item->setData(Qt::UserRole, sit.key());
    srcList->addItem(item);
  }
  if (srcList->count() > 0) srcList->setCurrentRow(0);
  lay->addWidget(srcList, 1);

  lay->addWidget(new QLabel(QStringLiteral("② 选择目标原版角色 + 时装槽（可多选）：")));
  auto* tgtList = new QListWidget(&dlg);
  tgtList->setSelectionMode(QAbstractItemView::MultiSelection);
  for (int i = 0; i < targets.size(); ++i) {
    const Roster::CostumeTarget& t = targets.at(i);
    QString label = QString::fromUtf8(t.characode);
    if (!t.name.isEmpty()) label += QStringLiteral("  ") + QString::fromUtf8(t.name);
    label += QStringLiteral("   [时装 %1]").arg(t.costumeId);
    auto* item = new QListWidgetItem(label);
    item->setData(Qt::UserRole, i);
    tgtList->addItem(item);
  }
  lay->addWidget(tgtList, 1);

  auto* btnRow = new QHBoxLayout();
  auto* okBtn = new QPushButton(QStringLiteral("绑定并生成模组"), &dlg);
  auto* cancelBtn = new QPushButton(QStringLiteral("取消"), &dlg);
  btnRow->addWidget(okBtn, 1);
  btnRow->addWidget(cancelBtn, 1);
  lay->addLayout(btnRow);
  connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
  connect(okBtn, &QPushButton::clicked, &dlg, &QDialog::accept);

  if (dlg.exec() != QDialog::Accepted) return;
  if (!srcList->currentItem() || tgtList->selectedItems().isEmpty()) {
    QMessageBox::warning(this, QStringLiteral("招式绑时装"),
                         QStringLiteral("请选源招式包和至少一个目标时装。"));
    return;
  }

  const QByteArray srcCode = srcList->currentItem()->data(Qt::UserRole).toByteArray();
  // 找源模组目录：code 对应的模组根
  QString srcModDir;
  for (const Roster::Entry& e : adds) {
    if (e.code.split('_').first() == srcCode && !e.modDir.isEmpty()) {
      srcModDir = e.modDir;
      break;
    }
  }
  if (srcModDir.isEmpty()) {
    QMessageBox::warning(this, QStringLiteral("招式绑时装"),
                         QStringLiteral("找不到源模组目录。"));
    return;
  }

  QStringList msgs, errs;
  for (QListWidgetItem* item : tgtList->selectedItems()) {
    const int idx = item->data(Qt::UserRole).toInt();
    if (idx < 0 || idx >= targets.size()) continue;
    Roster::BindResult br = Roster::bindMovesetToCostume(
        m_modsPath, m_modlistFile, srcModDir,
        QString::fromUtf8(srcCode), targets.at(idx), m_game);
    msgs.append(br.messages);
    errs.append(br.errors);
  }
  QString report = msgs.join(QLatin1Char('\n'));
  if (!errs.isEmpty())
    report += QStringLiteral("\n\n错误:\n") + errs.join(QLatin1Char('\n'));
  QMessageBox::information(this, QStringLiteral("招式绑时装完成"), report);
}

}  // namespace nsc
