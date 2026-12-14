#include "nsc_roster_editor.h"

#include <QApplication>
#include <QDir>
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
#include <QPixmap>
#include <QIcon>
#include <QPushButton>
#include <QVBoxLayout>
#include <QMessageBox>
#include <QFile>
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

// 按 CSP_code 找内嵌头像（qrc: /nsc/icons/<code>.png），找不到返回空。
QPixmap RosterChar::icon() const
{
  if (codes.isEmpty()) return QPixmap();
  const QString code = QString::fromUtf8(codes.first()).trimmed();
  if (code.isEmpty()) return QPixmap();
  QPixmap pm(QStringLiteral(":/nsc/icons/") + code + QStringLiteral(".png"));
  if (!pm.isNull()) return pm;
  // 服装码可能是 kush00 -> 试去掉末尾两位找 base 头像
  if (code.size() > 2) {
    const QString base = code.left(code.size() - 2);
    QPixmap pm2(QStringLiteral(":/nsc/icons/") + base + QStringLiteral("00.png"));
    if (!pm2.isNull()) return pm2;
  }
  return QPixmap();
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

void RosterGrid::setData(int pages, const QVector<int>& occupant, const QVector<QPixmap>& icons)
{
  m_pages = qMax(2, pages);
  m_occupant = occupant;
  m_icons = icons;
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
          // 头像铺满格子左侧，角色码/编号叠在右侧文字。
          if (idx < m_icons.size() && !m_icons.at(idx).isNull()) {
            const QPixmap& pm = m_icons.at(idx);
            QRect ir = cell.adjusted(2, 2, -2, -2);
            ir.setWidth(qMin(ir.height(), ir.width() / 2));
            p.drawPixmap(ir, pm.scaled(ir.size(), Qt::KeepAspectRatio,
                                       Qt::SmoothTransformation));
          }
          p.setPen(palette().color(QPalette::WindowText));
          QFont f = font();
          f.setPointSize(qMax(7, f.pointSize() - 2));
          p.setFont(f);
          const int tx = cell.left() + (m_icons.value(idx).isNull() ? 2 : cell.width() / 2);
          p.drawText(QRect(tx, cell.top() + 2, cell.width() - tx + cell.left() - 2,
                           cell.height() - 4),
                     Qt::AlignCenter | Qt::TextWordWrap,
                     QStringLiteral("#%1").arg(idx));
          p.setFont(font());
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
  setWindowTitle(QStringLiteral("NSC/NS4 角色名单编辑器  [%1]").arg(game));
  setModal(false);
  resize(1120, 760);
  setFont(cjkFontRoster(font()));

  auto* root = new QVBoxLayout(this);
  auto* head = new QHBoxLayout();
  auto* title = new QLabel(QStringLiteral("拖拽左侧角色到右侧 page/slot 格子；双击格子放回角色池。"));
  title->setFont(cjkFontRoster(font()));
  head->addWidget(title, 1);

  auto* refreshBtn = new QPushButton(QStringLiteral("刷新"));
  auto* restoreBtn = new QPushButton(QStringLiteral("还原点 (Restore Roster)"));
  auto* clearBtn = new QPushButton(QStringLiteral("清除全部分配"));
  auto* saveBtn = new QPushButton(QStringLiteral("保存分配 (Save Roster)"));
  connect(refreshBtn, &QPushButton::clicked, this, &NscRosterEditor::refresh);
  connect(restoreBtn, &QPushButton::clicked, this, &NscRosterEditor::restoreRoster);
  connect(clearBtn, &QPushButton::clicked, this, &NscRosterEditor::clearAll);
  connect(saveBtn, &QPushButton::clicked, this, &NscRosterEditor::save);
  head->addWidget(refreshBtn);
  head->addWidget(restoreBtn);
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

  // 【关键】ADD 碎片里的 Page/Slot 是作者打包时写死的，常与用户当前游戏的
  // 原版选人表冲突（如舍人 P7/S11 压住大筒木一式 9ish00、玖辛奈 P1/S23
  // 占最后一格）。官方 NSC 管理器加载时把这些值作废、按原版表重新找空槽。
  // 这里同样处理：只有 ini 里由用户显式写过的 Page/Slot 才尊重，
  // 否则一律按空槽重新分配，绝不沿用碎片写死值。
  const QSet<QPair<int, int>> occupied = Roster::vanillaOccupiedSlots(m_basePath);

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

  // 按模组名排序，保证每次打开分配结果稳定（不因 ini 遍历顺序漂移）。
  QStringList keys = byIni.keys();
  keys.sort();

  QSet<QPair<int, int>> used;  // 本次分配给 ADD 的格，避免 ADD 之间再冲突
  for (const QString& key : keys) {
    RosterChar& c = byIni[key];

    // 判断该角色是否有「用户显式保存过」的分配：
    // 读它 ini 的显式表，只要任一 code 有 Page>=0 && Slot>0 就视为用户安排。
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

    // 显式位置若压在原版已占用格上，同样是坏的（碎片写死值就是这样混进
    // ini 的），必须作废重分配。只有「显式存在 AND 不与原版冲突 AND 未被
    // 其它 ADD 占用」才尊重——这才是用户真正拖出来的有效安排。
    const QPair<int, int> cur(c.page, c.slot);
    // slot 23/24 是每页最后一、二格——用户已确认该区放 ADD 会冲突，
    // 即便 ini 里有值也一律作废重分配。
    const bool lastTwo = c.slot >= 23;
    const bool conflicts = occupied.contains(cur) || used.contains(cur) || lastTwo;
    if (hasExplicit && c.page >= 0 && c.slot > 0 && !conflicts) {
      used.insert(cur);
      continue;
    }

    // 无显式分配（或只有碎片写死值）：作废，按原版表找真正空槽。
    int p = -1, s = -1;
    // lastSlot=22：避开每页最后一、二格（23/24）——用户已知该区会冲突。
    if (Roster::findFreeSlot(occupied, used, 8, 22, p, s)) {
      c.page = p;
      c.slot = s;
      used.insert(qMakePair(p, s));
    } else {
      // 22 格内无空位，退而求其次允许到 24（仍避开原版占用）。
      if (Roster::findFreeSlot(occupied, used, 8, 24, p, s)) {
        c.page = p;
        c.slot = s;
        used.insert(qMakePair(p, s));
      } else {
        c.page = -1;
        c.slot = -1;  // 实在没空位，留未分配，让用户手动放
      }
    }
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
  QVector<QPixmap> icons(m_chars.size());
  for (int i = 0; i < m_chars.size(); ++i) icons[i] = m_chars.at(i).icon();
  m_grid->setData(maxPage(), occ, icons);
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
    QPixmap pm = c.icon();
    if (!pm.isNull()) {
      item->setIcon(QIcon(pm.scaled(QSize(40, 40), Qt::KeepAspectRatio,
                                    Qt::SmoothTransformation)));
      item->setSizeHint(QSize(item->sizeHint().width(), 44));
    }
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

void NscRosterEditor::restoreRoster()
{
  const auto ans = QMessageBox::question(
      this, QStringLiteral("还原点 / Restore Roster"),
      QStringLiteral("确定还原名单？\n\n"
                     "与 NSC 管理器一致：所有启用 ADD 的 character_config.ini / "
                     "model_config.ini 将写入 EnableRosterChange=false，"
                     "并清除各 [CSP_code] 段的 Page/Slot/Costume。\n"
                     "下次启动游戏按原版选人表重编。"),
      QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
  if (ans != QMessageBox::Yes) return;

  // 收集所有启用 ADD 的 ini（去重），逐个走官方"禁用 roster change"语义。
  QSet<QString>inis;
  for (const auto& c : m_chars) if (!c.iniPath.isEmpty()) inis.insert(c.iniPath);

  QStringList errs;
  int done = 0;
  for (const QString& ini : inis) {
    QString err;
    if (Roster::clearAssignments(ini, &err)) ++done;
    else errs.append(err);
  }
  if (!errs.isEmpty())
    QMessageBox::warning(this, QStringLiteral("还原失败"), errs.join(QLatin1Char('\n')));
  else
    QMessageBox::information(this, QStringLiteral("已还原"),
        QStringLiteral("已还原 %1 个 ini（EnableRosterChange=false，清除显式分配）。\n"
                       "角色名单已恢复原版。").arg(done));
  refresh();
}

}  // namespace nsc
