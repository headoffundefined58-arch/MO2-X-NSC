#include "nsc_roster_editor.h"

#include <QApplication>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QColor>
#include <QFont>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QPoint>
#include <QLabel>
#include <QListWidget>
#include <QListWidgetItem>
#include <QMimeData>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPalette>
#include <QPushButton>
#include <QVBoxLayout>
#include <QMessageBox>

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

// ---------------------------------------------------------------------------
// RosterPool
// ---------------------------------------------------------------------------
RosterPool::RosterPool(QWidget* parent) : QListWidget(parent)
{
  setDragEnabled(true);
  setDragDropMode(QAbstractItemView::DragOnly);
  setSelectionMode(QAbstractItemView::SingleSelection);
  setFont(cjkFontRoster(font()));
  setToolTip(QStringLiteral("拖动角色到右侧格子；拖出格子放回此处即取消分配"));
}

// ---------------------------------------------------------------------------
// RosterGrid
// ---------------------------------------------------------------------------
RosterGrid::RosterGrid(QWidget* parent) : QWidget(parent)
{
  setAcceptDrops(true);
  setMouseTracking(true);
  setMinimumSize(760, 480);
  setFont(cjkFontRoster(font()));
}

void RosterGrid::setData(int pages, const QVector<int>& occupant)
{
  m_pages = qMax(2, pages);
  m_occupant = occupant;
  updateGeometry();
  update();
}

QSize RosterGrid::sizeHint() const
{
  return QSize(760, 120 + m_pages * 120);
}

bool RosterGrid::cellAt(const QPoint& pos, int& page, int& slot) const
{
  constexpr int x0 = 56, y0 = 26, cw = 108, ch = 64, gapX = 6, gapY = 28, pageH = 300;
  const int py = pos.y() - y0;
  if (py < 0) return false;
  page = py / pageH;
  if (page < 0 || page >= m_pages) return false;
  const int inPageY = py % pageH - 20;  // 跳过页标签行
  if (inPageY < 0) return false;
  const int row = inPageY / (ch + 4);
  const int px = pos.x() - x0;
  if (px < 0) return false;
  const int col = px / (cw + gapX);
  if (col < 0 || col > 5 || row < 0 || row > 3) return false;
  slot = row * 6 + col + 1;  // slot 1..24
  return true;
}

void RosterGrid::dragEnterEvent(QDragEnterEvent* e)
{
  if (e->mimeData()->hasFormat(QString::fromUtf8(kMime))) e->acceptProposedAction();
}

void RosterGrid::dragMoveEvent(QDragMoveEvent* e)
{
  int page = -1, slot = -1;
  if (cellAt(e->position().toPoint(), page, slot)) e->acceptProposedAction();
  else e->ignore();
}

void RosterGrid::dropEvent(QDropEvent* e)
{
  int page = -1, slot = -1;
  if (!cellAt(e->position().toPoint(), page, slot)) return;
  const QByteArray raw = e->mimeData()->data(QString::fromUtf8(kMime));
  bool ok = false;
  const int idx = raw.toInt(&ok);
  if (ok) {
    emit charDropped(idx, page, slot);
    e->acceptProposedAction();
  }
}

void RosterGrid::mouseDoubleClickEvent(QMouseEvent* e)
{
  int page = -1, slot = -1;
  if (!cellAt(e->position().toPoint(), page, slot)) return;
  const int idx = (page >= 0 && page < m_pages && slot >= 0 && slot <= 24)
                      ? m_occupant.value(page * 25 + slot, -1)
                      : -1;
  if (idx >= 0) emit charReturned(idx);
}

void RosterGrid::paintEvent(QPaintEvent*)
{
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, false);
  constexpr int x0 = 56, y0 = 26, cw = 108, ch = 64, gapX = 6, pageH = 300;
  const int w = width();
  p.fillRect(rect(), palette().color(QPalette::Window));

  // 列号
  p.setPen(palette().color(QPalette::Mid));
  for (int col = 0; col < 6; ++col) {
    const int x = x0 + col * (cw + gapX);
    p.drawText(QRect(x, 4, cw, 18), Qt::AlignCenter, QString::number(col + 1));
  }

  for (int pg = 0; pg < m_pages; ++pg) {
    const int py = y0 + pg * pageH;
    QFont pf = font();
    pf.setBold(true);
    p.setFont(pf);
    p.setPen(palette().color(QPalette::WindowText));
    p.drawText(QRect(4, py, 44, 20), Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("P%1").arg(pg));
    p.setFont(font());

    for (int row = 0; row < 4; ++row) {
      for (int col = 0; col < 6; ++col) {
        const int slot = row * 6 + col + 1;
        const int x = x0 + col * (cw + gapX);
        const int y = py + 20 + row * (ch + 4);
        const QRect cell(x, y, cw, ch);
        const int idx = m_occupant.value(pg * 25 + slot, -1);
        p.fillRect(cell, idx >= 0 ? QColor(0xE8, 0xF3, 0xE6)
                                  : palette().color(QPalette::Base));
        p.setPen(palette().color(QPalette::Mid));
        p.drawRect(cell);
        if (idx >= 0) {
          p.setPen(palette().color(QPalette::WindowText));
          p.drawText(cell.adjusted(3, 2, -3, -2), Qt::AlignCenter,
                     QStringLiteral("#%1").arg(idx));
        }
      }
    }
  }
  Q_UNUSED(w);
}

// ---------------------------------------------------------------------------
// NscRosterEditor
// ---------------------------------------------------------------------------
NscRosterEditor::NscRosterEditor(const QString& basePath, const QString& profile,
                                 const QString& game, QWidget* parent)
    : QDialog(parent), m_basePath(basePath), m_profile(profile), m_game(game)
{
  setWindowTitle(QStringLiteral("NSC/NS4 角色名单编辑器  [%1]  —  F3 关闭").arg(game));
  setModal(false);
  resize(1120, 760);
  setFont(cjkFontRoster(font()));

  auto* root = new QVBoxLayout(this);
  auto* head = new QHBoxLayout();
  auto* title = new QLabel(QStringLiteral("拖拽左侧角色到右侧 page/slot 格子；双击格子放回角色池。"));
  title->setFont(cjkFontRoster(font()));
  head->addWidget(title, 1);

  auto* refreshBtn = new QPushButton(QStringLiteral("刷新"));
  auto* clearBtn = new QPushButton(QStringLiteral("清除全部分配"));
  auto* saveBtn = new QPushButton(QStringLiteral("保存分配"));
  connect(refreshBtn, &QPushButton::clicked, this, &NscRosterEditor::refresh);
  connect(clearBtn, &QPushButton::clicked, this, &NscRosterEditor::clearAll);
  connect(saveBtn, &QPushButton::clicked, this, &NscRosterEditor::save);
  head->addWidget(refreshBtn);
  head->addWidget(clearBtn);
  head->addWidget(saveBtn);
  root->addLayout(head);

  auto* body = new QHBoxLayout();
  m_pool = new RosterPool();
  m_pool->setMinimumWidth(240);
  m_pool->setMaximumWidth(300);
  body->addWidget(m_pool);

  m_grid = new RosterGrid();
  body->addWidget(m_grid, 1);
  root->addLayout(body, 1);

  m_status = new QLabel();
  m_status->setFont(cjkFontRoster(font()));
  root->addWidget(m_status);

  connect(m_grid, &RosterGrid::charDropped, this, &NscRosterEditor::onCharDropped);
  connect(m_grid, &RosterGrid::charReturned, this, &NscRosterEditor::onCharReturned);

  refresh();
}

int NscRosterEditor::maxPage() const
{
  int mx = 7;  // 至少 8 页（0..7）
  for (const auto& c : m_chars) if (c.page > mx) mx = c.page;
  return qMin(mx + 1, 16);
}

void NscRosterEditor::loadChars()
{
  m_chars.clear();
  const QList<Roster::Entry> entries =
      Roster::listAddEntries(m_basePath, m_profile, m_game);

  // 按 iniPath 分组（一个 ini = 一个角色，多套服装共享 page/slot）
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
  for (auto it = byIni.constBegin(); it != byIni.constEnd(); ++it)
    m_chars.append(it.value());
}

void NscRosterEditor::rebuild()
{
  // occupant[page*25+slot] = charIndex
  QVector<int> occ(maxPage() * 25, -1);
  for (int i = 0; i < m_chars.size(); ++i) {
    const RosterChar& c = m_chars.at(i);
    if (c.page < 0 || c.slot < 0 || c.slot > 24 || c.page >= maxPage()) continue;
    occ[c.page * 25 + c.slot] = i;
  }
  m_grid->setData(maxPage(), occ);
  rebuildPool();
  if (m_status) {
    int assigned = 0;
    for (const auto& c : m_chars) if (c.page >= 0 && c.slot > 0) ++assigned;
    m_status->setText(QStringLiteral("共 %1 个角色，已分配 %2 个 · 当前游戏 %3")
                          .arg(m_chars.size()).arg(assigned).arg(m_game));
  }
}

void NscRosterEditor::rebuildPool()
{
  m_pool->clear();
  for (int i = 0; i < m_chars.size(); ++i) {
    const RosterChar& c = m_chars.at(i);
    QString label = c.name();
    if (c.codes.size() > 1) label += QStringLiteral(" ×%1").arg(c.codes.size());
    if (c.page >= 0 && c.slot > 0)
      label += QStringLiteral("  [P%1/S%2]").arg(c.page).arg(c.slot);
    else
      label += QStringLiteral("  [未分配]");
    auto* item = new QListWidgetItem(label);
    item->setData(Qt::UserRole, i);
    if (c.page >= 0 && c.slot > 0) item->setBackground(QColor(0xE8, 0xF3, 0xE6));
    m_pool->addItem(item);
  }
}

void NscRosterEditor::refresh()
{
  loadChars();
  rebuild();
}

void NscRosterEditor::onCharDropped(int charIndex, int page, int slot)
{
  if (charIndex < 0 || charIndex >= m_chars.size()) return;
  // 若目标格已有别的角色，把原角色退回未分配。
  for (int i = 0; i < m_chars.size(); ++i) {
    if (i != charIndex && m_chars[i].page == page && m_chars[i].slot == slot) {
      m_chars[i].page = -1;
      m_chars[i].slot = -1;
    }
  }
  m_chars[charIndex].page = page;
  m_chars[charIndex].slot = slot;
  rebuild();
}

void NscRosterEditor::onCharReturned(int charIndex)
{
  if (charIndex < 0 || charIndex >= m_chars.size()) return;
  m_chars[charIndex].page = -1;
  m_chars[charIndex].slot = -1;
  rebuild();
}

void NscRosterEditor::clearAll()
{
  for (auto& c : m_chars) { c.page = -1; c.slot = -1; }
  rebuild();
}

void NscRosterEditor::save()
{
  QStringList errs;
  int written = 0;
  // 按 ini 分组写回（一个 ini 一次写入，含其所有 code）
  QMap<QString, QList<QPair<QByteArray, Roster::Assign>>> byIni;
  for (const auto& c : m_chars) {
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
  for (auto it = byIni.constBegin(); it != byIni.constEnd(); ++it) {
    QString err;
    if (Roster::writeAssignments(it.key(), it.value(), m_game, &err)) ++written;
    else errs.append(err);
  }
  if (!errs.isEmpty()) {
    QMessageBox::warning(this, QStringLiteral("保存失败"), errs.join(QLatin1Char('\n')));
    return;
  }
  QMessageBox::information(this, QStringLiteral("已保存"),
      QStringLiteral("已写回 %1 个角色的分配。\n下次启动游戏时会按新分配重新编译。").arg(written));
}

}  // namespace nsc
