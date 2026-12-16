#include "nsc_roster_editor.h"

#include <QApplication>
#include <QColor>
#include <QDrag>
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

// 头像回退：内嵌的模板图（NSC 管理器 Resources/TemplateImages/template_icon.png）
static const char* kTemplateIcon = ":/nsc/icons/template_icon.png";

// 头像格统一布局：游戏槽位 / 占位忍者 / 占位时装共用。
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

/// CSP_code 末尾两位 = 时装序号；其余部分是绝对的角色代码。
/// 例：kush04 -> base=kush, index=4；8tnr_lx00 -> base=8tnr_lx, index=0。
static bool costumeBaseOf(const QByteArray& code, QByteArray& base, int& index)
{
  if (code.size() < 5 || code.size() > 10) return false;
  const char a = code.at(code.size() - 2);
  const char b = code.at(code.size() - 1);
  if (a < '0' || a > '9' || b < '0' || b > '9') return false;
  bool ok = false;
  index = code.right(2).toInt(&ok);
  if (!ok || index < 0 || index > 31) return false;
  base = code.left(code.size() - 2);
  for (char ch : base) {
    if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')) return true;
  }
  return false;
}

/// 原版忍者加时装时，ini/CSP 表可能只给出新增的那套 code。
/// 按绝对角色代码补齐 base00..baseN，避免用户手动填中间号。
static void expandCostumeCodes(RosterChar& c)
{
  if (c.codes.isEmpty()) return;
  QList<QByteArray> bases;
  QMap<QByteArray, int> maxIndex;
  QList<QByteArray> others;
  for (const QByteArray& code : c.codes) {
    QByteArray base;
    int idx = 0;
    if (costumeBaseOf(code, base, idx)) {
      if (!bases.contains(base)) bases.append(base);
      maxIndex[base] = qMax(maxIndex.value(base, -1), idx);
    } else {
      others.append(code);
    }
  }
  if (bases.isEmpty()) return;

  QList<QByteArray> expanded;
  for (const QByteArray& base : bases) {
    const int last = qMin(maxIndex.value(base, 0), 31);
    for (int i = 0; i <= last; ++i)
      expanded.append(base + QByteArray::number(i).rightJustified(2, '0'));
  }
  expanded.append(others);
  c.codes = expanded;
}

/// code 的绝对角色 base：末尾两位数字之前的字母数字部分。
/// kush04 -> kush ; 2tnd_01 -> 2tnd_ ; 3kkb00_xxx -> 保持整体（无两位数字结尾）。
static QByteArray costumeBase(const QByteArray& code)
{
  QByteArray base;
  int idx = 0;
  if (costumeBaseOf(code, base, idx)) return base;
  return code;
}

/// 原版忍者加时装 vs 添加忍者：
/// base（去掉末两位服装号）命中原版角色 base => 给原版忍者加时装，
/// 不是新忍者，不占新槽位；其 code 直接并入对应原版格的服装列表。
static bool isVanillaAddon(const QByteArray& code,
                           const QSet<QByteArray>& vanillaBases)
{
  const QByteArray base = costumeBase(code);
  if (base.isEmpty()) return false;
  // 也接受 base 前 4 字符匹配（如 2tnd_ 命中原版 2tnd）。
  if (vanillaBases.contains(base)) return true;
  if (base.size() >= 4 && vanillaBases.contains(base.left(4))) return true;
  return false;
}

// ---------------------------------------------------------------------------
// AvatarGrid：占位忍者/占位时装共用的头像格绘制与拖拽
// ---------------------------------------------------------------------------
AvatarGrid::AvatarGrid(QWidget* parent) : QWidget(parent)
{
  setMouseTracking(true);
  setFont(cjkFontRoster(font()));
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
  if (m_pressed < 0) return;
  if ((e->position().toPoint() - m_pressPos).manhattanLength() <
      QApplication::startDragDistance())
    return;

  QMimeData* md = mimeDataFor(m_pressed);
  if (!md) return;
  QDrag drag(this);
  drag.setMimeData(md);
  QPixmap pm = m_tiles.at(m_pressed).icon;
  if (pm.isNull()) pm = QPixmap(QString::fromUtf8(kTemplateIcon));
  drag.setPixmap(pm.scaled(QSize(64, 64), Qt::KeepAspectRatio,
                           Qt::SmoothTransformation));
  drag.setHotSpot(QPoint(32, 32));
  drag.exec(Qt::CopyAction);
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

    if (!t.icon.isNull()) {
      p.drawPixmap(cell, t.icon.scaled(cell.size(), Qt::IgnoreAspectRatio,
                                       Qt::SmoothTransformation));
    } else {
      p.fillRect(cell, QColor(0x18, 0x1C, 0x2B));
    }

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
  setToolTip(QStringLiteral("拖动忍者到左侧游戏槽位即可分配"));
}

void PlaceholderGrid::setChars(const QList<RosterChar>& chars,
                               const QVector<QPixmap>& icons)
{
  QVector<AvatarTile> tiles;
  tiles.reserve(chars.size());
  for (int i = 0; i < chars.size(); ++i) {
    const RosterChar& c = chars.at(i);
    AvatarTile t;
    t.code = c.name();
    t.icon = icons.value(i);
    t.charIndex = i;
    t.costumeIndex = -1;
    if (c.codes.size() > 1)
      t.badge = QStringLiteral("×%1").arg(c.codes.size());
    tiles.append(t);
  }
  setTiles(tiles);
}

QMimeData* PlaceholderGrid::mimeDataFor(int index) const
{
  if (index < 0 || index >= m_tiles.size()) return nullptr;
  QMimeData* md = new QMimeData;
  md->setText(m_tiles.at(index).code);
  md->setData(QString::fromUtf8(kRosterCharMime), QByteArray::number(index));
  return md;
}

// ---------------------------------------------------------------------------
// PlaceholderCostumeGrid
// ---------------------------------------------------------------------------
PlaceholderCostumeGrid::PlaceholderCostumeGrid(QWidget* parent) : AvatarGrid(parent)
{
  setToolTip(QStringLiteral("拖动时装到「时装列表」即可追加"));
}

void PlaceholderCostumeGrid::setCostumes(int charIndex,
                                         const QList<QByteArray>& codes,
                                         const QVector<QPixmap>& icons)
{
  m_charIndex = charIndex;
  QVector<AvatarTile> tiles;
  tiles.reserve(codes.size());
  for (int i = 0; i < codes.size(); ++i) {
    AvatarTile t;
    t.code = QString::fromUtf8(codes.at(i));
    t.icon = icons.value(i);
    t.charIndex = m_charIndex;
    t.costumeIndex = i;
    t.badge = QString::number(i + 1);
    tiles.append(t);
  }
  setTiles(tiles);
}

QMimeData* PlaceholderCostumeGrid::mimeDataFor(int index) const
{
  if (index < 0 || index >= m_tiles.size()) return nullptr;
  const AvatarTile& t = m_tiles.at(index);
  QMimeData* md = new QMimeData;
  md->setText(t.code);
  md->setData(QString::fromUtf8(kRosterCostumeMime),
              QByteArray::number(t.charIndex) + ":" +
                  QByteArray::number(t.costumeIndex));
  return md;
}

// ---------------------------------------------------------------------------
// CostumeList
// ---------------------------------------------------------------------------
CostumeList::CostumeList(QWidget* parent) : QListWidget(parent)
{
  setAcceptDrops(true);
  setDragDropMode(QAbstractItemView::DropOnly);
  setFont(cjkFontRoster(font()));
  setToolTip(QStringLiteral("拖入占位忍者或占位时装，追加到当前格"));
}

void CostumeList::dragEnterEvent(QDragEnterEvent* e)
{
  if (e->mimeData()->hasFormat(QString::fromUtf8(kRosterCharMime)) ||
      e->mimeData()->hasFormat(QString::fromUtf8(kRosterCostumeMime)))
    e->acceptProposedAction();
  else
    e->ignore();
}

void CostumeList::dragMoveEvent(QDragMoveEvent* e)
{
  if (e->mimeData()->hasFormat(QString::fromUtf8(kRosterCharMime)) ||
      e->mimeData()->hasFormat(QString::fromUtf8(kRosterCostumeMime)))
    e->acceptProposedAction();
  else
    e->ignore();
}

void CostumeList::dropEvent(QDropEvent* e)
{
  const QMimeData* md = e->mimeData();
  if (md->hasFormat(QString::fromUtf8(kRosterCharMime))) {
    bool ok = false;
    const int ci = md->data(QString::fromUtf8(kRosterCharMime)).toInt(&ok);
    if (ok) { emit charDropped(ci); e->acceptProposedAction(); }
  } else if (md->hasFormat(QString::fromUtf8(kRosterCostumeMime))) {
    const QList<QByteArray> parts = md->data(QString::fromUtf8(kRosterCostumeMime)).split(':');
    if (parts.size() == 2) {
      bool ok1 = false, ok2 = false;
      const int ci = parts.at(0).toInt(&ok1);
      const int xi = parts.at(1).toInt(&ok2);
      if (ok1 && ok2) { emit costumeDropped(ci, xi); e->acceptProposedAction(); }
    }
  }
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
  // 固定 3 列 × 8 行 = 24 格，头像填满；与占位头像格完全同尺寸。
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
  return slot >= 1 && slot <= 24;  // 24 格全可交互（含空格），不再按非空截断。
}

void GameSlots::mousePressEvent(QMouseEvent* e)
{
  int slot = -1;
  if (cellAt(e->position().toPoint(), slot)) emit slotClicked(slot);
}

void GameSlots::mouseDoubleClickEvent(QMouseEvent* e)
{
  int slot = -1;
  if (cellAt(e->position().toPoint(), slot)) emit slotCleared(slot);
}

void GameSlots::dragEnterEvent(QDragEnterEvent* e)
{
  if (e->mimeData()->hasFormat(QString::fromUtf8(kRosterCharMime))) e->acceptProposedAction();
}

void GameSlots::dragMoveEvent(QDragMoveEvent* e)
{
  int slot = -1;
  if (e->mimeData()->hasFormat(QString::fromUtf8(kRosterCharMime)) &&
      cellAt(e->position().toPoint(), slot)) e->acceptProposedAction();
  else e->ignore();
}

void GameSlots::dropEvent(QDropEvent* e)
{
  int slot = -1;
  if (!cellAt(e->position().toPoint(), slot)) return;
  bool ok = false;
  const int idx = e->mimeData()->data(QString::fromUtf8(kRosterCharMime)).toInt(&ok);
  if (ok) {
    emit charDropped(idx, slot);
    e->acceptProposedAction();
  }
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

    // 头像填满整格（仿官方 Image Stretch=Fill），未占用格用暗底。
    if (!c.icons.isEmpty() && !c.icons.first().isNull()) {
      p.drawPixmap(cell, c.icons.first().scaled(cell.size(), Qt::IgnoreAspectRatio,
                                               Qt::SmoothTransformation));
    } else {
      p.fillRect(cell, QColor(0x18, 0x1C, 0x2B));
    }
    p.setPen(c.isAdd ? QColor(0x5C, 0xC8, 0xFF) : palette().color(QPalette::Mid));
    p.drawRect(cell.adjusted(0, 0, -1, -1));

    // 底部细条：左角色码、右格号（官方样式，无页码）。
    QFont f = font();
    f.setPointSize(9);
    f.setBold(true);
    p.setFont(f);
    QFontMetrics fm(f);
    if (!c.codes.isEmpty()) {
      QString code = QString::fromUtf8(c.codes.first());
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
// NscRosterEditor
// ---------------------------------------------------------------------------
NscRosterEditor::NscRosterEditor(const QString& basePath, const QString& profile,
                                 const QString& game, QWidget* parent)
    : QDialog(parent), m_basePath(basePath), m_profile(profile), m_game(game)
{
  setWindowTitle(QStringLiteral("NSC/NS4 角色名单编辑器  [%1]").arg(game));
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
  pageRow->addWidget(m_pageSpin);
  pageRow->addStretch(1);
  root->addLayout(pageRow);

  auto* buttons = new QHBoxLayout();
  auto* restoreBtn = new QPushButton(QStringLiteral("还原点"));
  auto* saveBtn = new QPushButton(QStringLiteral("保存分配"));
  restoreBtn->setFont(cjkFontRoster(font()));
  saveBtn->setFont(cjkFontRoster(font()));
  buttons->addWidget(restoreBtn, 1);
  buttons->addWidget(saveBtn, 1);
  root->addLayout(buttons);

  connect(m_pageSpin, QOverload<int>::of(&QSpinBox::valueChanged),
          this, &NscRosterEditor::onPageChanged);
  connect(m_slots, &GameSlots::slotClicked, this, &NscRosterEditor::onSlotClicked);
  connect(m_slots, &GameSlots::slotCleared, this, &NscRosterEditor::onSlotCleared);
  connect(m_slots, &GameSlots::charDropped, this, &NscRosterEditor::onCharDropped);
  connect(m_placeholders, &PlaceholderGrid::clicked,
          this, &NscRosterEditor::onPlaceholderClicked);
  connect(m_slotCostumes, &CostumeList::charDropped,
          this, &NscRosterEditor::onCharCostumeDropped);
  connect(m_slotCostumes, &CostumeList::costumeDropped,
          this, &NscRosterEditor::onCostumeDropped);
  connect(restoreBtn, &QPushButton::clicked, this, &NscRosterEditor::restoreRoster);
  connect(saveBtn, &QPushButton::clicked, this, &NscRosterEditor::save);

  m_iconSource = new IconSource::IconSource(m_basePath + QStringLiteral("/mods"));
  m_vanillaRows = Roster::vanillaRows(m_game);
  m_vanilla = Roster::vanillaOccupiedSlots(m_basePath, m_game);
  loadChars();
  m_pageSpin->setRange(0, maxPage());
  m_currentPage = m_pageSpin->value();
  rebuild();
}

int NscRosterEditor::maxPage() const
{
  // NSC 管理器 IntegerUpDown: Minimum=0, Maximum=65565。允许翻到任意空页，
  // 才能把 ADD 拖到有空位的页面里（不再锁死在 0..7）。
  return 65565;
}

/// 某页第一个真正空闲的格：非原版占用、非任何已分配 ADD。
/// 对应 NSC 管理器 FreeSlotOnPage：从 1 起找第一个没被占的 slot。
int NscRosterEditor::firstFreeSlotOnPage(int page) const
{
  for (int s = 1; s <= 24; ++s) {
    if (s >= 23) break;  // 末两格用户已知冲突，跳过
    if (m_vanilla.contains(qMakePair(page, s))) continue;
    if (m_slotOwner.contains(page * 25 + s)) continue;
    return s;
  }
  return -1;
}

QPixmap NscRosterEditor::iconFor(const QByteArray& code) const
{
  const QString c = QString::fromUtf8(code).trimmed();
  QPixmap pm(QStringLiteral(":/nsc/icons/") + c + QStringLiteral(".png"));
  if (!pm.isNull()) return pm;
  // 服装 code 回退到同角色的 00 头像。
  // 标准 kush01 -> kush00；带下划线 2tnd_01 -> 2tnd00；超长码取前 4 位。
  if (c.size() > 2) {
    const QByteArray base = costumeBase(code);
    const QString b = QString::fromUtf8(base);
    QStringList cands;
    cands << (b + QStringLiteral("00.png"));
    if (b.size() >= 4) cands << (b.left(4) + QStringLiteral("00.png"));
    cands << (c.left(c.size() - 2) + QStringLiteral("00.png"));
    for (const QString& name : cands) {
      QPixmap pm2(QStringLiteral(":/nsc/icons/") + name);
      if (!pm2.isNull()) return pm2;
    }
  }
  return QPixmap(QString::fromUtf8(kTemplateIcon));
}

/// ADD 头像：与官方 NSC 管理器一致——优先用 mod 根目录的 mod_icon.png。
/// 官方 LoadModList: IconPath = <mod_config.ini 所在目录>\mod_icon.png，
/// 再赋给 rosterEntry.CharacterIconPath 显示在格子/占位区。
/// mod_icon.png 是作者做的角色方头像（已实测），XFBIN 解密只作为无图时的回退。
QPixmap NscRosterEditor::iconForMod(const QString& modDir, const QByteArray& code) const
{
  const QString key = modDir + QLatin1Char('|') + QString::fromUtf8(code);
  const auto cached = m_modIconCache.constFind(key);
  if (cached != m_modIconCache.constEnd()) return cached.value();

  QPixmap pm;
  // 主来源：模组资产 charicon XFBIN（xorshift128 解密 + 内嵌 PNG）——真实角色头像。
  // mod_icon.png 是 NSC 管理器/nsc_gallery 展示模组信息用的，不是角色头像，仅兜底。
  if (!modDir.isEmpty() && m_iconSource) {
    const QByteArray png = m_iconSource->iconPng(modDir, code);
    if (!png.isEmpty()) pm.loadFromData(png, "PNG");
  }
  if (pm.isNull() && !modDir.isEmpty()) {
    const QString iconPath = modDir + QStringLiteral("/mod_icon.png");
    if (QFileInfo::exists(iconPath)) pm.load(iconPath);
  }
  if (pm.isNull()) pm = QPixmap(QString::fromUtf8(kTemplateIcon));
  m_modIconCache.insert(key, pm);
  return pm;
}

void NscRosterEditor::loadChars()
{
  m_chars.clear();
  const QList<Roster::Entry> entries =
      Roster::listAddEntries(m_basePath, m_profile, m_game);

  // 基准表整表 = 官方 CharacterFullList：拖放后整表写回，原版槽位也可被移动。
  QString baseErr;
  m_fullList = Roster::readBaseTable(m_basePath, m_game, &baseErr);
  if (m_fullList.isEmpty()) m_fullList = m_vanillaRows;

  // 原版角色 base 集合 + base->原版 (page,slot) 映射。
  QSet<QByteArray> vanillaBases;
  QMap<QByteArray, QPair<int, int>> vanillaSlotOf;
  for (const auto& row : m_vanillaRows) {
    if (row.page < 0 || row.slot <= 0) continue;
    const QByteArray base = row.code.left(4);
    vanillaBases.insert(base);
    if (!vanillaSlotOf.contains(base)) vanillaSlotOf.insert(base, qMakePair(row.page, row.slot));
  }

  // ADD 分两类：
  //  ① 原版时装：注册 ini 的 [ModManager] Characode 命中原版 base →
 //     并入该原版角色所在格的服装列表，坐标以作者 ini 的 Slot 为准，不占新槽。
  //  ② ADD 忍者：必须占一个独立忍者槽位（page/slot），与官方 ReplaceSlots 一致。
  QMap<QString, RosterChar> byIni;
  m_vanillaAddons.clear();
  for (const auto& e : entries) {
    if (e.iniPath.isEmpty()) continue;

    const QByteArray iniCode = Roster::modCharacode(e.iniPath).trimmed().toUtf8();
    const bool iniBaseIsVanilla = !iniCode.isEmpty() &&
        (vanillaBases.contains(iniCode.left(4)) || vanillaBases.contains(iniCode));
    const bool codeBaseIsVanilla = isVanillaAddon(e.code, vanillaBases);

    if (iniBaseIsVanilla || codeBaseIsVanilla) {
      // 目标原版角色：优先按 ini Characode，其次按 code 前缀。
      QByteArray target = iniCode.left(4);
      if (target.isEmpty()) target = costumeBase(e.code).left(4);
      auto vit = vanillaSlotOf.constFind(target);
      if (vit == vanillaSlotOf.constEnd())
        vit = vanillaSlotOf.constFind(costumeBase(e.code).left(4));
      if (vit != vanillaSlotOf.constEnd()) {
        // 作者 ini 的 Slot 优先（时装模组的 Slot 就是目标原版槽）。
        int slot = vit.value().second;
        if (e.slot > 0) slot = e.slot;
        const int key = vit.value().first * 25 + slot;
        VanillaAddonGroup& grp = m_vanillaAddons[key];
        if (grp.iniPath.isEmpty()) grp.iniPath = e.iniPath;
        if (!grp.codes.contains(e.code)) grp.codes.append(e.code);
        continue;
      }
    }

    RosterChar& c = byIni[e.iniPath];
    if (c.iniPath.isEmpty()) {
      c.iniPath = e.iniPath;
      c.modDir = e.modDir;
      c.page = e.page;
      c.slot = e.slot;
    }
    if (!c.codes.contains(e.code)) c.codes.append(e.code);
  }

  QStringList keys = byIni.keys();
  keys.sort();
  QSet<QPair<int, int>> used;
  for (const QString& key : keys) {
    RosterChar& c = byIni[key];
    expandCostumeCodes(c);
    bool hasExplicit = false;
    const QMap<QByteArray, Roster::Assign> assigns =
        Roster::readAssignments(c.modDir, m_game);
    for (const QByteArray& code : c.codes) {
      const auto it = assigns.constFind(code.toLower());
      if (it != assigns.constEnd() && it->page >= 0 && it->slot > 0) {
        hasExplicit = true;
        break;
      }
    }
    const QPair<int, int> cur(c.page, c.slot);
    const bool conflicts = m_vanilla.contains(cur) || used.contains(cur) || c.slot >= 23;
    if (hasExplicit && c.page >= 0 && c.slot > 0 && !conflicts) {
      used.insert(cur);
      continue;
    }
    int p = -1, s = -1;
    if (Roster::findFreeSlot(m_vanilla, used, 8, 22, p, s) ||
        Roster::findFreeSlot(m_vanilla, used, 8, 24, p, s)) {
      c.page = p;
      c.slot = s;
      used.insert(qMakePair(p, s));
    } else {
      c.page = -1;
      c.slot = -1;
    }
  }
  for (auto it = byIni.constBegin(); it != byIni.constEnd(); ++it)
    m_chars.append(it.value());
}

void NscRosterEditor::rebuild()
{
  rebuildSlots();
  rebuildPlaceholders();
  showSlotCostumes(m_selectedSlot);
  showPlaceholderCostumes(m_selectedPlaceholder);
}

void NscRosterEditor::rebuildSlots()
{
  QVector<GameSlots::Cell> cells(25);
  // 用工具链工作基准表整表（含被拖放后的原版槽位），等价官方 CharacterFullList。
  for (const auto& row : m_fullList) {
    if (row.page != m_currentPage || row.slot < 1 || row.slot > 24) continue;
    cells[row.slot].codes.append(row.code);
    cells[row.slot].icons.append(iconFor(row.code));
  }
  // 原版忍者加的时装：并入对应原版格的服装列表，用内嵌原版头像。
  for (auto it = m_vanillaAddons.constBegin(); it != m_vanillaAddons.constEnd(); ++it) {
    const int key = it.key();
    if (key / 25 != m_currentPage) continue;
    const int slot = key % 25;
    if (slot < 1 || slot > 24) continue;
    for (const auto& code : it.value().codes) {
      if (cells[slot].codes.contains(code)) continue;
      cells[slot].codes.append(code);
      cells[slot].icons.append(iconFor(code));
    }
  }
  m_slotOwner.clear();
  for (int i = 0; i < m_chars.size(); ++i) {
    const RosterChar& c = m_chars.at(i);
    if (c.page != m_currentPage || c.slot < 1 || c.slot > 24) continue;
    GameSlots::Cell cell;
    for (const auto& code : c.codes) {
      cell.codes.append(code);
      // ADD 头像取自模组资产 charicon XFBIN（真实角色图标，非 mod_icon.png）。
      cell.icons.append(iconForMod(c.modDir, code));
    }
    cell.isAdd = true;
    cells[c.slot] = cell;
    m_slotOwner.insert(m_currentPage * 25 + c.slot, i);
  }
  m_currentCells = cells;
  m_slots->setCells(cells, m_currentPage);
}

void NscRosterEditor::rebuildPlaceholders()
{
  QVector<QPixmap> icons;
  icons.reserve(m_chars.size());
  for (const auto& c : m_chars)
    icons.append(iconForMod(c.modDir, c.codes.isEmpty() ? QByteArray() : c.codes.first()));
  m_placeholders->setChars(m_chars, icons);
  m_placeholders->setSelected(m_selectedPlaceholder);
}

void NscRosterEditor::showSlotCostumes(int slot)
{
  m_slotCostumes->clear();
  if (slot < 1 || slot >= m_currentCells.size()) return;
  const GameSlots::Cell& cell = m_currentCells.at(slot);
  for (int i = 0; i < cell.codes.size(); ++i) {
    QString label = QString::fromUtf8(cell.codes.at(i));
    if (i > 0) label += QStringLiteral("  [%1]").arg(i);
    auto* item = new QListWidgetItem(label);
    if (i < cell.icons.size() && !cell.icons.at(i).isNull()) {
      item->setIcon(QIcon(cell.icons.at(i).scaled(QSize(36, 36),
                                                 Qt::KeepAspectRatio,
                                                 Qt::SmoothTransformation)));
      item->setSizeHint(QSize(item->sizeHint().width(), 40));
    }
    m_slotCostumes->addItem(item);
  }
}

void NscRosterEditor::showPlaceholderCostumes(int charIndex)
{
  if (charIndex < 0 || charIndex >= m_chars.size()) {
    m_placeholderCostumes->setCostumes(-1, QList<QByteArray>(), QVector<QPixmap>());
    return;
  }
  const RosterChar& c = m_chars.at(charIndex);
  QVector<QPixmap> icons;
  icons.reserve(c.codes.size());
  // 占位时装：按各自 CSP_code 取对应服装的真实角色图标。
  for (int i = 0; i < c.codes.size(); ++i) icons.append(iconForMod(c.modDir, c.codes.at(i)));
  m_placeholderCostumes->setCostumes(charIndex, c.codes, icons);
}

void NscRosterEditor::onPageChanged(int page)
{
  m_currentPage = page;
  m_selectedSlot = 1;
  rebuildSlots();
  showSlotCostumes(1);
}

void NscRosterEditor::onSlotClicked(int slot)
{
  m_selectedSlot = slot;
  showSlotCostumes(slot);
}

/// 把某角色全部 CSP_code 的坐标同步到基准表整表（等价官方整表 SaveFileAs）。
void NscRosterEditor::syncFullList(const RosterChar& c)
{
  for (const auto& code : c.codes) {
    for (auto& row : m_fullList) {
      if (row.code.compare(code, Qt::CaseInsensitive) != 0) continue;
      row.page = c.page;
      row.slot = c.slot;
      // 该 code 在角色内的服装序号：第 0 套是独立忍者槽位（costume=0）。
      row.costume = c.codes.indexOf(code);
    }
  }
}

void NscRosterEditor::onSlotCleared(int slot)
{
  const auto it = m_slotOwner.constFind(m_currentPage * 25 + slot);
  if (it == m_slotOwner.constEnd()) return;
  RosterChar& c = m_chars[*it];
  c.page = -1;
  c.slot = -1;
  syncFullList(c);
  rebuild();
}

void NscRosterEditor::onPlaceholderClicked(int index)
{
  m_selectedPlaceholder = index;
  showPlaceholderCostumes(index);
}

void NscRosterEditor::onCharDropped(int charIndex, int slot)
{
  if (charIndex < 0 || charIndex >= m_chars.size() || slot < 1) return;

  // 目标格若是原版角色（含末格 9nns），绝不能覆盖：改落到该页第一个空位。
  // 对应 NSC 管理器 FreeSlotOnPage——只找空位，不顶替原版。
  if (m_vanilla.contains(qMakePair(m_currentPage, slot))) {
    const int free = firstFreeSlotOnPage(m_currentPage);
    if (free < 0) return;  // 该页无空位，放弃放置
    slot = free;
  }

  const auto it = m_slotOwner.constFind(m_currentPage * 25 + slot);
  if (it != m_slotOwner.constEnd() && *it != charIndex) {
    RosterChar& old = m_chars[*it];
    old.page = -1;
    old.slot = -1;
  }
  RosterChar& c = m_chars[charIndex];
  c.page = m_currentPage;
  c.slot = slot;
  syncFullList(c);
  m_selectedPlaceholder = charIndex;
  rebuild();
}

/// 占位忍者拖入「时装列表」：把整组 code 按当前选中格的下一个 costume 追加。
/// 对应源码 MoveOnlyBaseCostume(-1, src, page) + ConvertCostumeToSlot 的语义。
void NscRosterEditor::onCharCostumeDropped(int charIndex)
{
  if (charIndex < 0 || charIndex >= m_chars.size()) return;
  RosterChar& src = m_chars[charIndex];
  // 整组忍者直接落到当前选中格（整组 codes 共占一格，成为该格的时装）。
  src.page = m_currentPage;
  src.slot = m_selectedSlot;
  syncFullList(src);
  m_selectedPlaceholder = charIndex;
  rebuild();
}

/// 占位时装拖入「时装列表」：单个 code 塞进当前选中格，costume 取 max+1。
void NscRosterEditor::onCostumeDropped(int charIndex, int costumeIndex)
{
  if (charIndex < 0 || charIndex >= m_chars.size()) return;
  const RosterChar& src = m_chars.at(charIndex);
  if (costumeIndex < 0 || costumeIndex >= src.codes.size()) return;

  RosterChar append;
  append.iniPath = src.iniPath;
  append.modDir = src.modDir;
  append.codes.append(src.codes.at(costumeIndex));
  append.page = m_currentPage;
  append.slot = m_selectedSlot;
  m_chars.append(append);
  syncFullList(append);
  m_selectedPlaceholder = charIndex;
  rebuild();
}

void NscRosterEditor::save()
{
  QStringList errs;
  QMap<QString, QList<QPair<QByteArray, Roster::Assign>>> byIni;
  QSet<QString> clearInis;
  for (const auto& c : m_chars) {
    if (c.iniPath.isEmpty()) continue;
    if (c.page < 0 || c.slot <= 0) {
      clearInis.insert(c.iniPath);
      continue;
    }
    QList<QPair<QByteArray, Roster::Assign>> items;
    for (int i = 0; i < c.codes.size(); ++i) {
      Roster::Assign a;
      a.page = c.page;
      a.slot = c.slot;
      a.costume = i;
      items.append(qMakePair(c.codes.at(i), a));
    }
    byIni[c.iniPath].append(items);
  }
  for (const QString& ini : clearInis) {
    if (byIni.contains(ini)) continue;
    QString err;
    if (!Roster::clearAssignments(ini, &err)) errs.append(err);
  }
  for (auto it = byIni.constBegin(); it != byIni.constEnd(); ++it) {
    QString err;
    if (!Roster::writeAssignments(it.key(), it.value(), m_game, &err)) errs.append(err);
  }
  // 原版时装并入原版格后：把目标 (page,slot,costume) 写回 model_config.ini 的
  // [ModManager] 段——官方 SaveRoster 正是这样写时装坐标，编译器据此加载。
  for (auto it = m_vanillaAddons.constBegin(); it != m_vanillaAddons.constEnd(); ++it) {
    const VanillaAddonGroup& grp = it.value();
    if (grp.iniPath.isEmpty()) continue;
    const int page = it.key() / 25;
    const int slot = it.key() % 25;
    Roster::Assign a;
    a.page = page;
    a.slot = slot;
    a.costume = 0;
    QString err;
    if (!Roster::writeCostumeAssignment(grp.iniPath, a, &err)) errs.append(err);
  }
  // 官方 SaveRoster 最后一步：整表写回工具链工作基准表。
  {
    QString err;
    if (!Roster::writeBaseTable(m_basePath, m_game, m_fullList, &err)) errs.append(err);
  }
  if (!errs.isEmpty()) {
    QMessageBox::warning(this, QStringLiteral("保存失败"), errs.join(QLatin1Char('\n')));
    return;
  }
  QMessageBox::information(this, QStringLiteral("已保存"), QStringLiteral("分配已保存。"));
}

void NscRosterEditor::restoreRoster()
{
  const auto ans = QMessageBox::question(
      this, QStringLiteral("还原点"), QStringLiteral("确定还原名单？"),
      QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
  if (ans != QMessageBox::Yes) return;

  // 官方 RestoreRoster 第一步：用 vanilla.xfbin 覆盖工作基准表。
  QStringList errs;
  {
    QString err;
    if (!Roster::restoreBaseTable(m_basePath, m_game, &err)) errs.append(err);
  }
  QSet<QString> inis;
  for (const auto& c : m_chars) if (!c.iniPath.isEmpty()) inis.insert(c.iniPath);
  for (const QString& ini : inis) {
    QString err;
    if (!Roster::clearAssignments(ini, &err)) errs.append(err);
  }
  if (!errs.isEmpty())
    QMessageBox::warning(this, QStringLiteral("还原失败"), errs.join(QLatin1Char('\n')));
  else
    QMessageBox::information(this, QStringLiteral("已还原"), QStringLiteral("名单已还原。"));
  loadChars();
  m_pageSpin->setRange(0, maxPage());
  rebuild();
}

}  // namespace nsc
