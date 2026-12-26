#include "nsc_right_panel.h"

#include <QAbstractItemModel>
#include <QAbstractItemView>
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QItemSelectionModel>
#include <QLabel>
#include <QPixmap>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QTreeView>
#include <QVBoxLayout>
#include <QVariant>
#include <QVector>

#include "imoinfo.h"
#include "nsc_meta.h"
#include "nsc_roster.h"

namespace {

constexpr int kColumns = 5;
constexpr int kCellW = 78;
constexpr int kCellH = 102;
constexpr int kPixmapSide = 52;

const char* kCellStyleOff =
    "#nscCostumeCell{background:transparent;border:1px solid #454f5b;"
    "border-radius:5px;}";
const char* kCellStyleActive =
    "#nscCostumeCell{background:#244a63;border:1px solid #4ea8de;"
    "border-radius:5px;}";
const char* kCellStyleOn =
    "#nscCostumeCell{background:#d8f3ff;border:2px solid #00a8e8;"
    "border-radius:5px;}";

QFont cjkFont(const QFont& base)
{
  QFont f = base;
  static const QStringList available = QFontDatabase().families();
  static const QStringList candidates{
      QStringLiteral("Microsoft YaHei"), QStringLiteral("微软雅黑"),
      QStringLiteral("Microsoft JhengHei"), QStringLiteral("SimSun"),
      QStringLiteral("Noto Sans CJK SC")};
  for (const QString& fam : candidates) {
    for (const QString& inst : available) {
      if (inst.contains(fam, Qt::CaseInsensitive)) {
        f.setFamily(fam);
        return f;
      }
    }
  }
  return f;
}

bool validCode(const QString& s)
{
  if (s.size() < 4 || s.size() > 8) return false;
  for (const QChar c : s) {
    if (!c.isLetterOrNumber()) return false;
  }
  return true;
}

QString iconForCode(const QString& code, const QSet<QString>& iconCodes)
{
  if (iconCodes.contains(code)) {
    return QStringLiteral(":/nsc/icons/") + code + QStringLiteral(".png");
  }
  if (code.size() >= 4) {
    const QString base = code.left(4);
    const QString base00 = base + QStringLiteral("00");
    if (iconCodes.contains(base00)) {
      return QStringLiteral(":/nsc/icons/") + base00 + QStringLiteral(".png");
    }
    for (const QString& c : iconCodes) {
      if (c.startsWith(base)) {
        return QStringLiteral(":/nsc/icons/") + c + QStringLiteral(".png");
      }
    }
  }
  return QString();
}

}  // namespace

QString NscRightPanel::elideText(const QString& text, int maxChars,
                                 const QFont& font)
{
  QString t = text;
  t.replace(QLatin1Char('\r'), QLatin1Char(' '));
  t.replace(QLatin1Char('\n'), QLatin1Char(' '));
  t = t.simplified();
  const QFontMetrics fm(font);
  const int charW = fm.horizontalAdvance(QStringLiteral("中"));
  return fm.elidedText(t, Qt::ElideRight,
                       maxChars * (charW > 1 ? charW : 1));
}

NscRightPanel::NscRightPanel(MOBase::IOrganizer* organizer, const QString& game,
                             QAbstractItemView* modView, QWidget* parent)
    : QWidget(parent), m_organizer(organizer), m_game(game), m_modView(modView)
{
  setObjectName(QStringLiteral("nscRightPanel"));
  auto* outer = new QVBoxLayout(this);
  outer->setContentsMargins(4, 4, 4, 4);
  outer->setSpacing(4);

  m_summary = new QLabel(this);
  m_summary->setFont(cjkFont(m_summary->font()));
  m_summary->setStyleSheet(QStringLiteral("color:#9aa7b4;font-size:8pt;"));
  outer->addWidget(m_summary);

  m_scroll = new QScrollArea(this);
  m_scroll->setWidgetResizable(true);
  m_scroll->setFrameShape(QFrame::NoFrame);
  m_scroll->setStyleSheet(QStringLiteral("background:transparent;"));
  auto* gridHost = new QWidget(m_scroll);
  m_grid = new QGridLayout(gridHost);
  m_grid->setContentsMargins(2, 2, 2, 2);
  m_grid->setHorizontalSpacing(3);
  m_grid->setVerticalSpacing(3);
  m_grid->setAlignment(Qt::AlignTop | Qt::AlignLeft);
  m_scroll->setWidget(gridHost);
  outer->addWidget(m_scroll, 1);

  // 头像资源代码集合（编辑器同款资产）。
  QSet<QString> iconCodes;
  const QDir iconDir(QStringLiteral(":/nsc/icons"));
  const QStringList files = iconDir.entryList(
      QStringList{QStringLiteral("*.png")}, QDir::Files, QDir::Name);
  for (const QString& f : files) {
    if (f.compare(QStringLiteral("template_icon.png"), Qt::CaseInsensitive) == 0)
      continue;
    const QString code = QFileInfo(f).completeBaseName().toLower();
    if (validCode(code)) iconCodes.insert(code);
  }
  m_allCodes = iconCodes;

  // 编辑器表单的全部 CSP_code（含没有独立头像的时装变体）。
  for (const auto& row : nsc::Roster::vanillaRows(m_game)) {
    const QString code = QString::fromLatin1(row.code).trimmed().toLower();
    if (validCode(code)) m_allCodes.insert(code);
  }
  // 用属性传给 buildRoster，避免静态状态跨实例。
  setProperty("nscIconCodes", QVariant::fromValue(iconCodes));

  m_timer = new QTimer(this);
  m_timer->setInterval(2000);
  connect(m_timer, &QTimer::timeout, this, &NscRightPanel::tick);
  m_timer->start();

  refresh();
}

QString NscRightPanel::sanitizeKey(const QString& s)
{
  QString out = s;
  for (const QChar c : {QChar('/'), QChar('\\'), QChar(':'), QChar('*'),
                        QChar('?'), QChar('"'), QChar('<'), QChar('>'),
                        QChar('|')}) {
    out.replace(c, QLatin1Char('_'));
  }
  out = out.trimmed();
  return out.isEmpty() ? QStringLiteral("mod") : out;
}

QString NscRightPanel::modsDir() const
{
  return m_organizer ? m_organizer->basePath() + QStringLiteral("/mods") : QString();
}

QString NscRightPanel::modlistPath() const
{
  if (!m_organizer) return QString();
  return m_organizer->basePath() + QStringLiteral("/profiles/") +
         m_organizer->profileName() + QStringLiteral("/modlist.txt");
}

QStringList NscRightPanel::enabledMods(const QString& path) const
{
  QStringList out;
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return out;
  while (!f.atEnd()) {
    const QString line = QString::fromUtf8(f.readLine()).trimmed();
    if (line.startsWith(QLatin1Char('+'))) {
      const QString name = line.mid(1).trimmed();
      if (!name.isEmpty()) out.append(name);
    }
  }
  return out;
}

QSet<QString> NscRightPanel::codesForMod(const QString& modDir)
{
  QSet<QString> out;
  auto addCode = [&](const QString& raw) {
    const QString low = raw.trimmed().toLower();
    if (!validCode(low)) return;
    // 精确 6 位 CSP_code；4 位基码补该角色的全部时装代码。
    if (m_allCodes.contains(low) && low.size() >= 6) {
      out.insert(low);
    } else if (low.size() == 4) {
      for (const QString& code : m_allCodes) {
        if (code.startsWith(low)) out.insert(code);
      }
    } else if (low.size() > 4) {
      const QString base4 = low.left(4);
      if (m_allCodes.contains(low)) out.insert(low);
      for (const QString& code : m_allCodes) {
        if (code.startsWith(base4)) out.insert(code);
      }
    }
  };

  // 1) 最权威：模组内 characterSelectParam.xfbin 的 CSP_code（ADD 与替换时装通吃）。
  QDirIterator it(modDir, QStringList{QStringLiteral("characterSelectParam.xfbin")},
                  QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
  while (it.hasNext()) {
    const QString p = it.next();
    if (!p.contains(QStringLiteral("/select/"), Qt::CaseInsensitive)) continue;
    for (const QString& code : nsc::Roster::readSelectParamCodes(p)) {
      addCode(code);
    }
  }

  // 2) 注册 ini 的 [ModManager] Characode（逗号分隔的角色基码）。
  for (const QString& cfg : {QStringLiteral("mod_config.ini"),
                             QStringLiteral("stage_config.ini")}) {
    const QString p = modDir + QLatin1Char('/') + cfg;
    if (!QFileInfo::exists(p)) continue;
    const QString cc = nsc::Roster::modCharacode(p);
    for (const QString& part : cc.split(QLatin1Char(','))) addCode(part);
  }

  // 3) 目录名兜底（部分散铺模组没有 CSP 碎片）。
  const QDir chars(modDir + QStringLiteral("/Characters"));
  if (chars.exists()) {
    for (const QString& d : chars.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
      addCode(d);
  }
  const QDir models(modDir + QStringLiteral("/Models"));
  if (models.exists()) {
    for (const QString& d : models.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
      const int us = d.indexOf(QLatin1Char('_'));
      if (us > 0) addCode(d.left(us) + d.mid(us + 1));
      else addCode(d);
    }
  }

  // 4) 散铺时装模组：spc/ 与 spcload/ 文件名以 4 位角色基码开头，
  //    例如 8tmrbod1.xfbin -> 8tmr、3hanprm.bin.xfbin -> 3han。
  static const QRegularExpression kBaseRe(
      QStringLiteral("^([0-9][a-z]{3})"), QRegularExpression::CaseInsensitiveOption);
  for (const QString& sub : {QStringLiteral("spc"), QStringLiteral("spcload")}) {
    const QDir d(modDir + QLatin1Char('/') + sub);
    if (!d.exists()) continue;
    for (const QString& f : d.entryList(QDir::Files | QDir::Hidden)) {
      const auto m = kBaseRe.match(f);
      if (!m.hasMatch()) continue;
      // 只认时装主体/参数文件，排除 awa/eff/acc 等共享特效附件。
      const QString rest = f.mid(4);
      if (!rest.startsWith(QLatin1String("bod"), Qt::CaseInsensitive) &&
          !rest.startsWith(QLatin1String("prm"), Qt::CaseInsensitive) &&
          !rest.startsWith(QLatin1String("face"), Qt::CaseInsensitive) &&
          !rest.startsWith(QLatin1String("hair"), Qt::CaseInsensitive)) {
        continue;
      }
      const QString base = m.captured(1).toLower();
      bool matched = false;
      for (const QString& code : m_allCodes) {
        if (code.startsWith(base)) {
          out.insert(code);
          matched = true;
        }
      }
      // ADD 角色不在原版表单里时，以 4 位基码单独列出（空头像 + 代码）。
      if (!matched) out.insert(base);
    }
  }

  return out;
}

void NscRightPanel::scrollToRow(const QString& key)
{
  auto it = m_cells.constFind(key);
  if (it == m_cells.constEnd() || !m_scroll) return;
  QWidget* cell = it.value();
  if (m_grid) m_grid->activate();
  const int target = qMax(0, cell->y() -
                               (m_scroll->viewport()->height() - cell->height()) / 2);
  m_scroll->verticalScrollBar()->setValue(target);
  m_scroll->ensureWidgetVisible(cell, 0, 0);
}

void NscRightPanel::highlight(const QSet<QString>& codes)
{
  QString firstKey;
  for (const QString& key : m_rowOrder) {
    const QString code = m_cellCodes.value(key);
    if (!codes.contains(code)) continue;
    if (firstKey.isEmpty()) firstKey = key;
    auto it = m_cells.constFind(key);
    if (it != m_cells.constEnd()) {
      it.value()->setStyleSheet(QLatin1String(kCellStyleOn));
    }
  }
  for (const QString& key : m_rowOrder) {
    const QString code = m_cellCodes.value(key);
    if (codes.contains(code)) continue;
    auto it = m_cells.constFind(key);
    if (it == m_cells.constEnd()) continue;
    const bool active = m_activeCodes.contains(code);
    it.value()->setStyleSheet(QLatin1String(
        active ? kCellStyleActive : kCellStyleOff));
  }
  if (!firstKey.isEmpty()) {
    scrollToRow(firstKey);
    QTimer::singleShot(0, this, [this, firstKey]() { scrollToRow(firstKey); });
  }
}

void NscRightPanel::selectCodeInModList(const QString& code)
{
  if (!m_modView || !m_modView->model()) return;
  QStringList owners = m_codeMods.value(code);
  if (owners.isEmpty() && code.size() >= 4) {
    const QString base = code.left(4);
    for (auto it = m_codeMods.constBegin(); it != m_codeMods.constEnd(); ++it) {
      if (it.key().startsWith(base)) owners.append(it.value());
    }
  }
  if (owners.isEmpty()) return;

  auto* model = m_modView->model();
  auto findIndex = [&](auto&& self, const QModelIndex& parent,
                       const QStringList& wants) -> QModelIndex {
    for (int r = 0; r < model->rowCount(parent); ++r) {
      const QModelIndex idx = model->index(r, 0, parent);
      const QString shown = model->data(idx, Qt::DisplayRole).toString();
      for (const QString& want : wants) {
        if (shown.compare(want, Qt::CaseInsensitive) == 0) return idx;
      }
      const QModelIndex hit = self(self, idx, wants);
      if (hit.isValid()) return hit;
    }
    return QModelIndex();
  };
  for (const QString& internal : owners) {
    QStringList texts;
    texts << internal;
    if (m_organizer && m_organizer->modList()) {
      texts << m_organizer->modList()->displayName(internal);
    }
    const QModelIndex hit = findIndex(findIndex, QModelIndex(), texts);
    if (!hit.isValid()) continue;
    if (auto* tree = qobject_cast<QTreeView*>(m_modView)) {
      tree->expand(hit.parent());
    }
    m_modView->scrollTo(hit, QAbstractItemView::PositionAtCenter);
    if (m_modView->selectionModel()) {
      m_modView->selectionModel()->setCurrentIndex(
          hit, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    }
    return;
  }
}

bool NscRightPanel::eventFilter(QObject* obj, QEvent* event)
{
  if (event->type() == QEvent::MouseButtonPress) {
    for (auto it = m_cells.constBegin(); it != m_cells.constEnd(); ++it) {
      if (it.value() != obj) continue;
      selectCodeInModList(m_cellCodes.value(it.key()));
      return true;
    }
  }
  return QWidget::eventFilter(obj, event);
}

void NscRightPanel::buildRoster()
{
  while (QLayoutItem* item = m_grid->takeAt(0)) {
    if (QWidget* w = item->widget()) w->deleteLater();
    delete item;
  }
  m_cells.clear();
  m_cellCodes.clear();
  m_rowOrder.clear();
  m_codeMods.clear();
  m_activeCodes.clear();
  const QSet<QString> iconCodes =
      property("nscIconCodes").value<QSet<QString>>();

  const QString mdir = modsDir();
  const QStringList enabled = enabledMods(modlistPath());

  // 收集启用模组对应的忍者代码 + 归属模组名。
  for (const QString& name : enabled) {
    const QString modDir = mdir + QLatin1Char('/') + name;
    if (!QFileInfo(modDir).isDir()) continue;
    const QSet<QString> codes = codesForMod(modDir);
    m_activeCodes.unite(codes);
    for (const QString& code : codes) {
      if (!m_codeMods[code].contains(name)) m_codeMods[code].append(name);
    }
  }

  // 完整编辑器表单顺序：每一行 = 一个 CSP_code 的某个时装序号。
  struct RowSpec {
    QString code;
    QString key;
    int page = -1;
    int slot = -1;
    int costume = 0;
  };
  QList<RowSpec> specs;
  QSet<QString> seenCodes;
  const QList<nsc::Roster::VanillaRow> rows = nsc::Roster::vanillaRows(m_game);
  for (const auto& row : rows) {
    const QString code = QString::fromLatin1(row.code).trimmed().toLower();
    if (!validCode(code)) continue;
    const QString key = QStringLiteral("%1#%2").arg(code).arg(row.costume);
    specs.append(RowSpec{code, key, row.page, row.slot, row.costume});
    seenCodes.insert(code);
  }
  // ADD 新角色不在原版表单里，按代码序追加在末尾。
  QStringList extras;
  for (const QString& code : m_activeCodes) {
    if (!seenCodes.contains(code)) extras.append(code);
  }
  extras.sort();
  for (const QString& code : extras) {
    specs.append(RowSpec{code, code + QStringLiteral("#-1"), -1, -1, 0});
  }

  int idx = 0;
  for (const auto& spec : specs) {
    const bool active = m_activeCodes.contains(spec.code);
    auto* cell = new QFrame();
    cell->setObjectName(QStringLiteral("nscCostumeCell"));
    cell->setFixedSize(kCellW, kCellH);
    cell->setStyleSheet(QLatin1String(
        active ? kCellStyleActive : kCellStyleOff));
    cell->setCursor(active ? Qt::PointingHandCursor : Qt::ArrowCursor);
    cell->installEventFilter(this);
    auto* v = new QVBoxLayout(cell);
    v->setContentsMargins(2, 2, 2, 2);
    v->setSpacing(0);

    auto* img = new QLabel(cell);
    img->setFixedSize(kPixmapSide, kPixmapSide);
    img->setAlignment(Qt::AlignCenter);
    const QString iconPath = iconForCode(spec.code, iconCodes);
    if (!iconPath.isEmpty()) {
      const QPixmap pm(iconPath);
      if (!pm.isNull()) {
        img->setPixmap(pm.scaled(kPixmapSide, kPixmapSide, Qt::KeepAspectRatio,
                                 Qt::SmoothTransformation));
      }
    }
    v->addWidget(img, 0, Qt::AlignCenter);

    auto* lbl = new QLabel(spec.code, cell);
    lbl->setAlignment(Qt::AlignCenter);
    QFont cf = cjkFont(lbl->font());
    cf.setPointSizeF(7.0);
    lbl->setFont(cf);
    lbl->setStyleSheet(QStringLiteral("color:#c8d6e5;"));
    v->addWidget(lbl, 0, Qt::AlignCenter);

    if (spec.costume > 0) {
      auto* tag = new QLabel(QStringLiteral("时装%1").arg(spec.costume), cell);
      tag->setAlignment(Qt::AlignCenter);
      QFont tf = cjkFont(tag->font());
      tf.setPointSizeF(6.5);
      tag->setFont(tf);
      tag->setStyleSheet(QStringLiteral("color:#7f8fa0;"));
      v->addWidget(tag, 0, Qt::AlignCenter);
    }

    QString tip = spec.code;
    if (spec.page >= 0) {
      tip += QStringLiteral(" · 第%1页 格%2 时装%3")
                 .arg(spec.page + 1)
                 .arg(spec.slot)
                 .arg(spec.costume);
    }
    if (m_codeMods.contains(spec.code)) {
      tip += QStringLiteral("\n") + m_codeMods.value(spec.code).join(
                                        QStringLiteral("、"));
    }
    cell->setToolTip(tip);

    m_grid->addWidget(cell, idx / kColumns, idx % kColumns);
    m_cells.insert(spec.key, cell);
    m_cellCodes.insert(spec.key, spec.code);
    m_rowOrder.append(spec.key);
    ++idx;
  }

  if (m_summary) {
    int modRows = 0;
    for (const QString& code : m_cellCodes) {
      if (m_activeCodes.contains(code)) ++modRows;
    }
    m_summary->setText(QStringLiteral("已启用 %1 个 · 时装 %2 项 · 模组 %3 项")
                           .arg(enabled.size())
                           .arg(specs.size())
                           .arg(modRows));
  }
}

void NscRightPanel::selectMod(const QString& modName)
{
  if (modName == m_currentMod) return;
  m_currentMod = modName;
  const QString modDir = modsDir() + QLatin1Char('/') + modName;
  const QSet<QString> codes =
      modName.isEmpty() ? QSet<QString>() : codesForMod(modDir);
  highlight(codes);
}

void NscRightPanel::tick()
{
  const QFileInfo fi(modlistPath());
  const QString stamp =
      fi.exists() ? QString::number(fi.lastModified().toMSecsSinceEpoch())
                  : QStringLiteral("<missing>");
  if (stamp != m_lastStamp) refresh();
}

void NscRightPanel::refresh()
{
  const QFileInfo fi(modlistPath());
  m_lastStamp = fi.exists()
                    ? QString::number(fi.lastModified().toMSecsSinceEpoch())
                    : QStringLiteral("<missing>");

  const QString old = m_currentMod;
  buildRoster();
  if (!old.isEmpty() &&
      QFileInfo(modsDir() + QLatin1Char('/') + old).isDir()) {
    m_currentMod.clear();
    selectMod(old);
  }
}
