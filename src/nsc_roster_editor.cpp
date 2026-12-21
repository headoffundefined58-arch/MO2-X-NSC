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
#include <QSettings>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QMessageBox>
#include <QSet>
#include <QShowEvent>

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
  setAcceptDrops(true);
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
// PlaceholderGrid
// ---------------------------------------------------------------------------
PlaceholderGrid::PlaceholderGrid(QWidget* parent) : AvatarGrid(parent)
{
  setToolTip(QStringLiteral("拖动 ADD 忍者到左侧游戏槽位；拖动到时装列表可转为时装形态"));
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

// ---------------------------------------------------------------------------
// CostumeList
// ---------------------------------------------------------------------------
CostumeList::CostumeList(ListKind kind, QWidget* parent) : QListWidget(parent)
  , m_kind(kind)
{
  setAcceptDrops(true);
  setDragDropMode(QAbstractItemView::DragDrop);
  setFont(cjkFontRoster(font()));
  setToolTip(QStringLiteral("同列表内拖动可排序；跨列表拖动可转独立槽或时装"));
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
  it.from = m_kind;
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
  const DragItem item = entryFromMime(e->mimeData());
  QListWidgetItem* hit = itemAt(e->position().toPoint());
  const int targetRow = hit ? row(hit) : -1;
  const DragItem target = (targetRow >= 0 && targetRow < m_items.size()) ? m_items.at(targetRow) : DragItem{};
  emit itemDropped(item);
  emit itemDroppedOn(item, target);
  e->acceptProposedAction();
}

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
  DragItem it = c.items.first();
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
// NscRosterEditor — 完整移植原版 CharacterRosterEditorViewModel
// ---------------------------------------------------------------------------
NscRosterEditor::NscRosterEditor(const QString& basePath, const QString& modsPath,
                                 const QString& modlistFile, const QString& game,
                                 QWidget* parent)
    : QDialog(parent), m_basePath(basePath), m_modsPath(modsPath),
      m_modlistFile(modlistFile), m_game(game)
{
  setWindowTitle(QStringLiteral("Character Roster Editor  [%1]").arg(game));
  setModal(false);
  resize(1720, 940);
  setFont(cjkFontRoster(font()));

  auto* root = new QVBoxLayout(this);
  auto* columns = new QHBoxLayout();
  m_slots = new GameSlots();
  m_slotCostumes = new CostumeList(ListKind::SlotCostumes);
  m_placeholders = new PlaceholderGrid();
  m_placeholderCostumes = new CostumeList(ListKind::PlaceholderCostumes);

  m_slotCostumes->setFont(cjkFontRoster(font()));
  m_slotCostumes->setMinimumWidth(240);
  m_placeholders->setMinimumWidth(330);
  m_placeholderCostumes->setFont(cjkFontRoster(font()));
  m_placeholderCostumes->setMinimumWidth(240);

  auto addColumn = [&](QWidget* w, const QString& title, int stretch) {
    auto* box = new QVBoxLayout();
    auto* label = new QLabel(title);
    label->setFont(cjkFontRoster(font()));
    box->addWidget(label);
    box->addWidget(w, 1);
    columns->addLayout(box, stretch);
  };
  addColumn(m_slots, QStringLiteral("游戏槽位（当前页）"), 1);
  addColumn(m_slotCostumes, QStringLiteral("槽位时装（选中格）"), 1);
  addColumn(m_placeholders, QStringLiteral("ADD 忍者（未分配）"), 1);
  addColumn(m_placeholderCostumes, QStringLiteral("占位忍者时装"), 1);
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
  auto* refreshBtn = new QPushButton(QStringLiteral("刷新列表"));
  auto* restoreBtn = new QPushButton(QStringLiteral("还原点"));
  auto* initialBtn = new QPushButton(QStringLiteral("还原初始表"));
  auto* saveBtn = new QPushButton(QStringLiteral("保存分配"));
  for (auto* b : {refreshBtn, restoreBtn, initialBtn, saveBtn}) {
    b->setFont(cjkFontRoster(font()));
    buttons->addWidget(b, 1);
  }
  refreshBtn->setToolTip(QStringLiteral("在 MO2 里增删/禁用模组后点此，待分配列表即时更新"));
  root->addLayout(buttons);

  auto* hint = new QLabel(QStringLiteral(
      "操作：同列拖动排序；跨列拖动可把忍者变时装、把时装提为独立槽；改完点「保存分配」，再到游戏内重新编译生效。"));
  hint->setFont(cjkFontRoster(font()));
  hint->setWordWrap(true);
  root->addWidget(hint);

  connect(m_pageSpin, QOverload<int>::of(&QSpinBox::valueChanged),
          this, &NscRosterEditor::onPageChanged);
  connect(m_slots, &GameSlots::slotClicked, this, &NscRosterEditor::onSlotClicked);
  connect(m_slots, &GameSlots::slotCleared, this, &NscRosterEditor::onSlotCleared);
  connect(m_slots, &GameSlots::itemDropped, this, &NscRosterEditor::onGameSlotDrop);
  connect(m_slotCostumes, &CostumeList::itemDroppedOn, this, &NscRosterEditor::onSlotCostumeDrop);
  connect(m_placeholders, &PlaceholderGrid::clicked, this, &NscRosterEditor::onPlaceholderClicked);
  connect(m_placeholders, &AvatarGrid::itemDropped, this, &NscRosterEditor::onPlaceholderDrop);
  connect(m_placeholderCostumes, &CostumeList::itemDroppedOn,
          this, &NscRosterEditor::onPlaceholderCostumeDrop);
  connect(refreshBtn, &QPushButton::clicked, this, &NscRosterEditor::refreshList);
  connect(restoreBtn, &QPushButton::clicked, this, &NscRosterEditor::restoreRoster);
  connect(initialBtn, &QPushButton::clicked, this, &NscRosterEditor::restoreInitialTable);
  connect(saveBtn, &QPushButton::clicked, this, &NscRosterEditor::save);

  m_iconSource = new IconSource::IconSource(m_modsPath);
  loadFullList();
  rebuild();
}

void NscRosterEditor::showEvent(QShowEvent* e)
{
  QDialog::showEvent(e);
  refreshList();
}

void NscRosterEditor::refreshList()
{
  m_pageSpin->setValue(0);
  m_currentPage = 0;
  m_selectedSlot = 1;
  m_selectedPhIndex = -1;
  m_selectedPhSlot = -1;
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
  if (slot < 1) return out;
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

void NscRosterEditor::sortFullList()
{
  std::stable_sort(m_fullList.begin(), m_fullList.end(),
                   [](const RosterEntry& a, const RosterEntry& b) {
                     if (a.page != b.page) return a.page < b.page;
                     if (a.slot != b.slot) return a.slot < b.slot;
                     return a.costume < b.costume;
                   });
}

// --- 原版 ReplaceSlots ---
void NscRosterEditor::replaceSlots(int sourcePage, int sourceSlot,
                                   int targetPage, int targetSlot)
{
  if (sourcePage == targetPage && targetSlot != -1 && targetSlot != sourceSlot) {
    for (auto& r : m_fullList) {
      if (r.page == sourcePage && r.slot == sourceSlot) r.slot = -1000;
      else if (r.page == targetPage && r.slot == targetSlot) r.slot = -2000;
    }
    for (auto& r : m_fullList) {
      if (r.page == sourcePage && r.slot == -1000) r.slot = targetSlot;
      else if (r.page == targetPage && r.slot == -2000) r.slot = sourceSlot;
    }
  } else {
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
    int nextCostume = dstCostume;
    for (auto& r : m_fullList) {
      if (r.page == sourcePage && r.slot == sourceSlot) {
        r.page = targetPage;
        r.slot = dstSlot;
        r.costume = nextCostume++;  // 多记录同组时依次编号，避免撞 costume
      }
    }
    for (auto& r : m_fullList)
      if (r.page == sourcePage && r.slot > sourceSlot && r.costume == 0) --r.slot;
  }
  sortFullList();
}

// --- 原版 MoveOnlyBaseCostume：整组移到目标页的空闲 slot ---
void NscRosterEditor::moveOnlyBaseCostume(int sourcePage, int sourceSlot, int targetPage)
{
  const int freeSlot = freeSlotOnPage(targetPage);
  for (auto& r : m_fullList)
    if (r.page == sourcePage && r.slot == sourceSlot) { r.page = targetPage; r.slot = freeSlot; }
  for (auto& r : m_fullList)
    if (r.page == sourcePage && r.slot > sourceSlot) --r.slot;
  sortFullList();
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
  sortFullList();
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
  sortFullList();
}

// --- 把一条记录追加为目标槽的下一个时装序号 ---
void NscRosterEditor::appendAsCostume(int srcPage, int srcSlot, int srcCostume,
                                      int dstPage, int dstSlot)
{
  int maxC = 0;
  for (const auto& r : m_fullList)
    if (r.page == dstPage && r.slot == dstSlot && r.costume > maxC) maxC = r.costume;
  for (auto& r : m_fullList) {
    if (r.page == srcPage && r.slot == srcSlot && r.costume == srcCostume) {
      r.page = dstPage;
      r.slot = dstSlot;
      r.costume = maxC + 1;
      break;
    }
  }
  sortFullList();
}

// --- LoadModList：读基准表 + 只保留「原版 + 当前启用 ADD」的记录 ---
// 实时性：每次调用都重新扫 modlist.txt（启用的 ADD）与基准表。
// 基准表里凡是既不属于内嵌完整原版表、又不属于当前启用 ADD 的 code，
// 一律视为「已删除/禁用 ADD 的历史残留」丢弃。
// ADD 只在 ini 存在显式 Page/Slot 时落到真实页；否则进占位区。
void NscRosterEditor::loadFullList()
{
  m_fullList.clear();
  m_meta.clear();

  const QList<Roster::Entry> adds = Roster::listAddEntries(m_modsPath, m_modlistFile, m_game);
  const bool ns4 = m_game.compare(QStringLiteral("NS4"), Qt::CaseInsensitive) == 0;

  // 显式分配判定：QSettings 读 ini 的 [code] Page/Slot；没有就是作者预设/未分配。
  QMap<QString, QMap<QString, bool>> explicitByIni;
  for (const auto& e : adds) {
    if (e.iniPath.isEmpty()) continue;
    auto& m = explicitByIni[e.iniPath];
    const QString grp = QString::fromUtf8(e.code);
    QSettings ini(e.iniPath, QSettings::IniFormat);
    const bool has = (ini.contains(grp + QStringLiteral("/Page")) &&
                      ini.contains(grp + QStringLiteral("/Slot"))) ||
                     (ini.contains(grp + QStringLiteral("/Page_NS4")) &&
                      ini.contains(grp + QStringLiteral("/Slot_NS4")));
    m.insert(grp.toLower(), has);
  }

  QSet<QByteArray> enabledAddCodes;
  QMap<QString, int> phSlotByIni;
  int nextPhSlot = 1;
  for (const auto& e : adds) {
    const QByteArray key = e.code.toLower().trimmed();
    enabledAddCodes.insert(key);
    EntryMeta& meta = m_meta[key];
    if (meta.modDir.isEmpty()) {
      meta.modDir = e.modDir;
      meta.iniPath = e.iniPath;
      if (!e.modIcon.isEmpty()) {
        QPixmap pm(e.modIcon);
        if (!pm.isNull()) meta.icon = pm;
      }
      if (meta.icon.isNull() && m_iconSource && !e.modDir.isEmpty()) {
        const QByteArray png = m_iconSource->iconPng(e.modDir, e.code);
        if (!png.isEmpty()) meta.icon.loadFromData(png, "PNG");
      }
    }

    RosterEntry ne;
    ne.code = e.code;
    const bool explicitAssign = explicitByIni.value(e.iniPath)
                                    .value(QString::fromUtf8(e.code).toLower(), false);
    if (explicitAssign && e.page >= 0 && e.slot >= 1) {
      ne.page = e.page;
      ne.slot = e.slot;
      ne.costume = e.costume >= 0 ? e.costume : 0;
    } else {
      int ps = phSlotByIni.value(e.iniPath, -1);
      if (ps < 0) { ps = nextPhSlot++; phSlotByIni.insert(e.iniPath, ps); }
      ne.page = -1;
      ne.slot = ps;
      // 作者原版逻辑：NS4 CSP 的 CostumeIndex 从 1 起，占位区改成从 0 起。
      ne.costume = e.costume > 0 ? (ns4 ? e.costume - 1 : e.costume) : 0;
    }
    m_fullList.append(ne);
  }

  const QList<Roster::VanillaRow> vanilla = Roster::vanillaRows(m_game);
  QSet<QByteArray> vanillaCodes;
  for (const auto& v : vanilla) vanillaCodes.insert(v.code.toLower().trimmed());

  QString err;
  QList<Roster::VanillaRow> rows = Roster::readBaseTable(m_basePath, m_game, &err);
  if (rows.isEmpty()) rows = vanilla;
  QSet<QByteArray> known;
  for (const auto& r : rows) {
    const QByteArray key = r.code.toLower().trimmed();
    if (enabledAddCodes.contains(key)) continue;  // ADD 用上面的权威坐标
    if (!vanillaCodes.isEmpty() && !vanillaCodes.contains(key)) continue;
    m_fullList.append(RosterEntry{r.code, r.page, r.slot, r.costume});
    known.insert(key);
  }
  Q_UNUSED(known);
  sortFullList();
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
    pm = it.value().icon;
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
    if (body.slot < 1 || body.slot > 24) continue;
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
    for (int k = 0; k < m_fullList.size(); ++k) {
      const RosterEntry& r = m_fullList.at(k);
      if (r.page < 0 && r.slot == body.slot && r.costume != 0)
        items.append(dragItemFor(k, ListKind::PlaceholderCostumes));
    }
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
  for (const int idx : placeholderCostumeIndices(m_selectedPhSlot)) {
    items.append(dragItemFor(idx, ListKind::PlaceholderCostumes));
    icons.append(iconForMod(m_fullList.at(idx)));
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
  for (int i = 0; i < m_fullList.size(); ++i) {
    if (m_fullList.at(i).page == m_currentPage && m_fullList.at(i).slot == slot) {
      moveOnlyBaseCostume(m_currentPage, slot, -1);
      break;
    }
  }
  rebuild();
}

void NscRosterEditor::onPlaceholderClicked(int index)
{
  m_selectedPhIndex = index;
  const QList<int> ph = placeholderIndices();
  m_selectedPhSlot = (index >= 0 && index < ph.size())
                         ? m_fullList.at(ph.at(index)).slot : -1;
  rebuildPlaceholderCostumes();
}

// 原版 LBoxSort_OnDrop 的完整 16 分支，按 (from, target) 分派。
void NscRosterEditor::onGameSlotDrop(int slot, DragItem item)
{
  const int page = m_currentPage;
  switch (item.from) {
    case ListKind::GameSlots:
      replaceSlots(page, item.slot, page, slot);
      break;
    case ListKind::Placeholders:
      moveOnlyBaseCostume(item.page, item.slot, page);
      break;
    case ListKind::SlotCostumes:
    case ListKind::PlaceholderCostumes:
      convertCostumeToSlot(item.page, item.slot, item.costume, page);
      break;
  }
  m_selectedSlot = slot;
  rebuild();
}

void NscRosterEditor::onSlotCostumeDrop(DragItem item, DragItem target)
{
  const int page = m_currentPage;
  const int slot = m_selectedSlot;
  switch (item.from) {
    case ListKind::GameSlots:
      if (item.slot != slot) replaceSlots(page, item.slot, page, slot);
      break;
    case ListKind::Placeholders:
      replaceSlots(item.page, item.slot, page, slot);
      break;
    case ListKind::SlotCostumes:
    case ListKind::PlaceholderCostumes:
      if (item.page == page && item.slot == slot && target.costume > 0 &&
          target.costume != item.costume)
        swapCostumeIndices(page, slot, item.costume, target.costume);
      else
        appendAsCostume(item.page, item.slot, item.costume, page, slot);
      break;
  }
  rebuild();
}

void NscRosterEditor::onPlaceholderDrop(DragItem item)
{
  switch (item.from) {
    case ListKind::GameSlots:
      moveOnlyBaseCostume(item.page, item.slot, -1);
      break;
    case ListKind::Placeholders:
      replaceSlots(item.page, item.slot, -1, -1);
      break;
    case ListKind::SlotCostumes:
    case ListKind::PlaceholderCostumes:
      convertCostumeToSlot(item.page, item.slot, item.costume, -1);
      break;
  }
  rebuild();
}

void NscRosterEditor::onPlaceholderCostumeDrop(DragItem item, DragItem target)
{
  const int slot = m_selectedPhSlot;
  if (slot < 1) {
    QMessageBox::information(this, QStringLiteral("操作提示"),
                             QStringLiteral("请先在「ADD 忍者（未分配）」里选中一个角色。"));
    return;
  }
  switch (item.from) {
    case ListKind::GameSlots:
      replaceSlots(item.page, item.slot, -1, slot);
      break;
    case ListKind::Placeholders:
      replaceSlots(item.page, item.slot, -1, slot);
      break;
    case ListKind::SlotCostumes:
    case ListKind::PlaceholderCostumes:
      if (item.page == -1 && item.slot == slot && target.costume > 0 &&
          target.costume != item.costume)
        swapCostumeIndices(-1, slot, item.costume, target.costume);
      else
        appendAsCostume(item.page, item.slot, item.costume, -1, slot);
      break;
  }
  rebuild();
}

// --- SaveRoster：按 CSP_code 写回各 mod ini + 整表 SaveFileAs ---
void NscRosterEditor::save()
{
  QStringList errs;

  // 撞槽校验：同一个 (page,slot,costume) 只能有一条记录。
  QSet<QByteArray> seen;
  for (const auto& r : m_fullList) {
    if (r.page < 0 || r.slot < 1) continue;  // 占位区不写回
    const QByteArray k = QByteArray::number(r.page) + ':' +
                         QByteArray::number(r.slot) + ':' +
                         QByteArray::number(r.costume);
    if (seen.contains(k)) {
      QMessageBox::warning(this, QStringLiteral("无法保存"),
                           QStringLiteral("检测到重复槽位：第 %1 页 第 %2 格 时装 %3。\n"
                                          "请先拖动错开再保存。")
                               .arg(r.page).arg(r.slot).arg(r.costume));
      return;
    }
    seen.insert(k);
  }

  const QList<Roster::Entry> adds = Roster::listAddEntries(m_modsPath, m_modlistFile, m_game);

  QMap<QString, QList<QPair<QByteArray, Roster::Assign>>> byIni;
  QMap<QString, Roster::Assign> costumeIni;
  for (const auto& e : adds) {
    if (e.iniPath.isEmpty()) continue;
    const QByteArray key = e.code.toLower();
    for (const auto& r : m_fullList) {
      if (r.code.toLower() != key) continue;
      Roster::Assign a;
      a.page = r.page;
      a.slot = r.slot;
      a.costume = r.costume;
      if (!Roster::modCharacode(e.iniPath).isEmpty()) {
        costumeIni.insert(e.iniPath, a);  // ADD 时装：作者格式写 [ModManager]
      } else if (r.costume == 0 || !costumeIni.contains(e.iniPath)) {
        byIni[e.iniPath].append(qMakePair(e.code, a));
      }
      break;
    }
  }

  for (auto it = byIni.constBegin(); it != byIni.constEnd(); ++it) {
    QString err;
    if (!Roster::writeAssignments(it.key(), it.value(), m_game, &err)) errs.append(err);
  }
  for (auto it = costumeIni.constBegin(); it != costumeIni.constEnd(); ++it) {
    QString err;
    if (!Roster::writeCostumeAssignment(it.key(), it.value(), &err)) errs.append(err);
  }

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

// --- 还原初始表：把 ADD 归属恢复成模组作者预设 ---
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
  refreshList();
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
  refreshList();
}

}  // namespace nsc
