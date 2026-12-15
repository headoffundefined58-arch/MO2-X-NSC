#include "nsc_roster_editor.h"

#include <QColor>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFont>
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
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QMessageBox>
#include <QSet>

#include <algorithm>

namespace nsc {

static const char* kMime = "application/x-nsc-roster-char";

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

QPixmap RosterChar::icon() const
{
  if (codes.isEmpty()) return QPixmap();
  const QString code = QString::fromUtf8(codes.first()).trimmed();
  if (code.isEmpty()) return QPixmap();
  QPixmap pm(QStringLiteral(":/nsc/icons/") + code + QStringLiteral(".png"));
  if (!pm.isNull()) return pm;
  if (code.size() > 2) {
    const QString base = code.left(code.size() - 2);
    QPixmap pm2(QStringLiteral(":/nsc/icons/") + base + QStringLiteral("00.png"));
    if (!pm2.isNull()) return pm2;
  }
  return QPixmap();
}

// ---------------------------------------------------------------------------
// PlaceholderList
// ---------------------------------------------------------------------------
PlaceholderList::PlaceholderList(QWidget* parent) : QListWidget(parent)
{
  setDragEnabled(true);
  setDragDropMode(QAbstractItemView::DragOnly);
  setSelectionMode(QAbstractItemView::SingleSelection);
  setFont(cjkFontRoster(font()));
  setToolTip(QStringLiteral("拖动忍者到左侧游戏槽位即可分配"));
}

// ---------------------------------------------------------------------------
// GameSlots
// ---------------------------------------------------------------------------
GameSlots::GameSlots(QWidget* parent) : QWidget(parent)
{
  setAcceptDrops(true);
  setMouseTracking(true);
  setMinimumSize(250, 640);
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
  // 固定 3 列 × 8 行 = 24 格，和原版选人网格一致；空格也要可见可选。
  return QSize(234, 12 + 8 * 80);
}

bool GameSlots::cellAt(const QPoint& pos, int& slot) const
{
  constexpr int x0 = 6, y0 = 6, cw = 70, ch = 74, gapX = 4, gapY = 4;
  const int col = (pos.x() - x0) / (cw + gapX);
  const int row = (pos.y() - y0) / (ch + gapY);
  if (col < 0 || col > 2 || row < 0 || row > 7) return false;
  const int x = pos.x() - x0 - col * (cw + gapX);
  const int y = pos.y() - y0 - row * (ch + gapY);
  if (x < 0 || x > cw || y < 0 || y > ch) return false;
  slot = row * 3 + col + 1;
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
  if (e->mimeData()->hasFormat(QString::fromUtf8(kMime))) e->acceptProposedAction();
}

void GameSlots::dragMoveEvent(QDragMoveEvent* e)
{
  int slot = -1;
  if (cellAt(e->position().toPoint(), slot)) e->acceptProposedAction();
  else e->ignore();
}

void GameSlots::dropEvent(QDropEvent* e)
{
  int slot = -1;
  if (!cellAt(e->position().toPoint(), slot)) return;
  bool ok = false;
  const int idx = e->mimeData()->data(QString::fromUtf8(kMime)).toInt(&ok);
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

  constexpr int x0 = 6, y0 = 6, cw = 70, ch = 74, gapX = 4, gapY = 4;
  const int last = qMin(m_cells.size() - 1, 24);

  for (int slot = 1; slot <= last; ++slot) {
    const int col = (slot - 1) % 3;
    const int row = (slot - 1) / 3;
    const QRect cell(x0 + col * (cw + gapX), y0 + row * (ch + gapY), cw, ch);
    const Cell& c = m_cells.at(slot);
    p.fillRect(cell, c.isAdd ? QColor(0x1B, 0x35, 0x5E) : QColor(0x18, 0x1C, 0x2B));
    p.setPen(c.isAdd ? QColor(0x5C, 0xC8, 0xFF) : palette().color(QPalette::Mid));
    p.drawRect(cell);

    if (!c.codes.isEmpty()) {
      if (!c.icons.isEmpty() && !c.icons.first().isNull())
        p.drawPixmap(cell.adjusted(1, 1, 1, -25),
                     c.icons.first().scaled(QSize(cw - 2, 60), Qt::KeepAspectRatio,
                                            Qt::SmoothTransformation));
      const QRect strip(cell.left() + 1, cell.bottom() - 25, cw - 2, 24);
      p.fillRect(strip, QColor(0x0A, 0x0E, 0x1A, 210));
      p.setPen(Qt::white);
      QFont f = font();
      f.setPointSize(8);
      f.setBold(true);
      p.setFont(f);
      QString code = QString::fromUtf8(c.codes.first());
      if (code.size() > 10) code = code.left(9) + QStringLiteral("…");
      p.drawText(QRect(strip.left(), strip.top(), strip.width(), 12),
                 Qt::AlignCenter, code);
      f.setPointSize(7);
      f.setBold(false);
      p.setFont(f);
      p.setPen(QColor(0xC8, 0xD6, 0xEC));
      p.drawText(QRect(strip.left(), strip.top() + 12, strip.width(), 11),
                 Qt::AlignCenter,
                 QStringLiteral("页%1/格%2").arg(m_page).arg(slot));
    }

    QFont nf = font();
    nf.setPointSize(10);
    nf.setBold(true);
    p.setFont(nf);
    p.setPen(Qt::black);
    p.drawText(cell.adjusted(2, 0, 0, -60), Qt::AlignLeft | Qt::AlignTop,
               QString::number(slot));
    p.setPen(Qt::white);
    p.drawText(cell.adjusted(1, -1, 1, -61), Qt::AlignLeft | Qt::AlignTop,
               QString::number(slot));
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
  resize(1010, 820);
  setFont(cjkFontRoster(font()));

  auto* root = new QVBoxLayout(this);

  auto* columns = new QHBoxLayout();
  m_slots = new GameSlots();
  m_slotCostumes = new QListWidget();
  m_placeholders = new PlaceholderList();
  m_placeholderCostumes = new QListWidget();
  m_slotCostumes->setFont(cjkFontRoster(font()));
  m_placeholderCostumes->setFont(cjkFontRoster(font()));
  m_slotCostumes->setMinimumWidth(170);
  m_placeholderCostumes->setMinimumWidth(170);
  m_placeholders->setMinimumWidth(235);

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
  connect(m_placeholders, &QListWidget::itemClicked,
          this, &NscRosterEditor::onPlaceholderClicked);
  connect(restoreBtn, &QPushButton::clicked, this, &NscRosterEditor::restoreRoster);
  connect(saveBtn, &QPushButton::clicked, this, &NscRosterEditor::save);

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
  if (c.size() > 2) {
    const QString base = c.left(c.size() - 2);
    QPixmap pm2(QStringLiteral(":/nsc/icons/") + base + QStringLiteral("00.png"));
    if (!pm2.isNull()) return pm2;
  }
  return QPixmap();
}

void NscRosterEditor::loadChars()
{
  m_chars.clear();
  const QList<Roster::Entry> entries =
      Roster::listAddEntries(m_basePath, m_profile, m_game);

  // ADD 碎片写死的 Page/Slot 不能当默认安排：只有 ini 显式保存过且不冲突
  // 才尊重，否则按完整原版表找空槽。
  QMap<QString, RosterChar> byIni;
  for (const auto& e : entries) {
    if (e.iniPath.isEmpty()) continue;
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
  for (const auto& row : m_vanillaRows) {
    if (row.page != m_currentPage || row.slot < 1 || row.slot > 24) continue;
    cells[row.slot].codes.append(row.code);
    cells[row.slot].icons.append(iconFor(row.code));
  }
  m_slotOwner.clear();
  for (int i = 0; i < m_chars.size(); ++i) {
    const RosterChar& c = m_chars.at(i);
    if (c.page != m_currentPage || c.slot < 1 || c.slot > 24) continue;
    GameSlots::Cell cell;
    for (const auto& code : c.codes) {
      cell.codes.append(code);
      cell.icons.append(iconFor(code));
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
  m_placeholders->clear();
  for (int i = 0; i < m_chars.size(); ++i) {
    const RosterChar& c = m_chars.at(i);
    QString label = QString::fromUtf8(c.codes.first());
    if (c.codes.size() > 1) label += QStringLiteral(" ×%1").arg(c.codes.size());
    if (c.page >= 0 && c.slot > 0)
      label += QStringLiteral("  [页%1/格%2]").arg(c.page).arg(c.slot);
    auto* item = new QListWidgetItem(label);
    item->setData(Qt::UserRole, i);
    const QPixmap pm = c.icon();
    if (!pm.isNull()) {
      item->setIcon(QIcon(pm.scaled(QSize(40, 40), Qt::KeepAspectRatio,
                                    Qt::SmoothTransformation)));
      item->setSizeHint(QSize(item->sizeHint().width(), 44));
    }
    m_placeholders->addItem(item);
  }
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
  m_placeholderCostumes->clear();
  if (charIndex < 0 || charIndex >= m_chars.size()) return;
  const RosterChar& c = m_chars.at(charIndex);
  for (int i = 0; i < c.codes.size(); ++i) {
    auto* item = new QListWidgetItem(QString::fromUtf8(c.codes.at(i)));
    const QPixmap pm = iconFor(c.codes.at(i));
    if (!pm.isNull()) {
      item->setIcon(QIcon(pm.scaled(QSize(36, 36), Qt::KeepAspectRatio,
                                    Qt::SmoothTransformation)));
      item->setSizeHint(QSize(item->sizeHint().width(), 40));
    }
    m_placeholderCostumes->addItem(item);
  }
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

void NscRosterEditor::onSlotCleared(int slot)
{
  const auto it = m_slotOwner.constFind(m_currentPage * 25 + slot);
  if (it == m_slotOwner.constEnd()) return;
  RosterChar& c = m_chars[*it];
  c.page = -1;
  c.slot = -1;
  rebuild();
}

void NscRosterEditor::onPlaceholderClicked(QListWidgetItem* item)
{
  if (!item) return;
  bool ok = false;
  const int idx = item->data(Qt::UserRole).toInt(&ok);
  if (ok) {
    m_selectedPlaceholder = idx;
    showPlaceholderCostumes(idx);
  }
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

  QSet<QString> inis;
  for (const auto& c : m_chars) if (!c.iniPath.isEmpty()) inis.insert(c.iniPath);
  QStringList errs;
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
