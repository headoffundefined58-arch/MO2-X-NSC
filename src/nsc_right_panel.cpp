#include "nsc_right_panel.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QLabel>
#include <QPixmap>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>
#include <QVector>

#include "imoinfo.h"
#include "nsc_meta.h"
#include "nsc_roster.h"

namespace {

constexpr int kColumns = 5;
constexpr int kCellW = 78;
constexpr int kCellH = 88;
constexpr int kPixmapSide = 56;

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
                             QWidget* parent)
    : QWidget(parent), m_organizer(organizer), m_game(game)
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
  const QDir iconDir(QStringLiteral(":/nsc/icons"));
  const QStringList files = iconDir.entryList(
      QStringList{QStringLiteral("*.png")}, QDir::Files, QDir::Name);
  for (const QString& f : files) {
    if (f.compare(QStringLiteral("template_icon.png"), Qt::CaseInsensitive) == 0)
      continue;
    const QString code = QFileInfo(f).completeBaseName().toLower();
    if (validCode(code)) m_allCodes.insert(code);
  }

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
  const auto cached = m_modCodes.constFind(modDir);
  if (cached != m_modCodes.constEnd()) return cached.value();

  QSet<QString> out;
  auto addCode = [&](const QString& raw) {
    const QString low = raw.trimmed().toLower();
    if (!validCode(low)) return;
    // 精确 6 位 CSP_code 优先；4 位基码补同角色全部头像。
    if (m_allCodes.contains(low)) {
      out.insert(low);
    } else if (low.size() == 4) {
      for (const QString& code : m_allCodes) {
        if (code.startsWith(low)) out.insert(code);
      }
    } else if (low.size() > 4) {
      const QString base4 = low.left(4);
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

  m_modCodes.insert(modDir, out);
  return out;
}

void NscRightPanel::highlight(const QSet<QString>& codes)
{
  for (auto it = m_cells.constBegin(); it != m_cells.constEnd(); ++it) {
    const bool active = m_cellLabels.contains(it.key());
    it.value()->setStyleSheet(QStringLiteral(
        codes.contains(it.key()) ? kCellStyleOn
                                 : (active ? kCellStyleActive : kCellStyleOff)));
  }
  for (const QString& code : codes) {
    if (auto it = m_cells.constFind(code); it != m_cells.constEnd()) {
      m_scroll->ensureWidgetVisible(it.value());
      break;
    }
  }
}

void NscRightPanel::buildRoster()
{
  while (QLayoutItem* item = m_grid->takeAt(0)) {
    if (QWidget* w = item->widget()) w->deleteLater();
    delete item;
  }
  m_cells.clear();
  m_cellLabels.clear();
  m_modCodes.clear();

  const QString mdir = modsDir();
  const QStringList enabled = enabledMods(modlistPath());

  // 收集启用模组对应的忍者代码 + 归属模组名。
  QMap<QString, QStringList> codeMods;
  QSet<QString> activeCodes;
  for (const QString& name : enabled) {
    const QString modDir = mdir + QLatin1Char('/') + name;
    if (!QFileInfo(modDir).isDir()) continue;
    const QSet<QString> codes = codesForMod(modDir);
    for (const QString& code : codes) {
      activeCodes.insert(code);
      if (!codeMods[code].contains(name)) codeMods[code].append(name);
    }
  }

  // 按 NSC 管理器编辑器表单（原版 characterSelectParam_vanilla.xfbin）顺序排。
  QStringList ordered;
  const QList<nsc::Roster::VanillaRow> rows =
      nsc::Roster::vanillaRows(m_game);
  for (const auto& row : rows) {
    const QString code = QString::fromLatin1(row.code).trimmed().toLower();
    if (!validCode(code)) continue;
    if (!m_allCodes.contains(code) && !activeCodes.contains(code)) continue;
    if (!ordered.contains(code)) ordered.append(code);
  }
  // ADD 新角色不在原版表单里，按代码序追加在末尾。
  QStringList extras;
  for (const QString& code : activeCodes) {
    if (!ordered.contains(code)) extras.append(code);
  }
  extras.sort();
  ordered.append(extras);

  int idx = 0;
  for (const QString& code : ordered) {
    auto* cell = new QFrame();
    cell->setObjectName(QStringLiteral("nscCostumeCell"));
    cell->setFixedSize(kCellW, kCellH);
    cell->setStyleSheet(QStringLiteral(
        activeCodes.contains(code) ? kCellStyleActive : kCellStyleOff));
    auto* v = new QVBoxLayout(cell);
    v->setContentsMargins(2, 2, 2, 2);
    v->setSpacing(1);

    auto* img = new QLabel(cell);
    img->setFixedSize(kPixmapSide, kPixmapSide);
    img->setAlignment(Qt::AlignCenter);
    const QPixmap pm(QStringLiteral(":/nsc/icons/") + code + QStringLiteral(".png"));
    if (!pm.isNull()) {
      img->setPixmap(pm.scaled(kPixmapSide, kPixmapSide, Qt::KeepAspectRatio,
                               Qt::SmoothTransformation));
    }
    v->addWidget(img, 0, Qt::AlignCenter);

    auto* lbl = new QLabel(code, cell);
    lbl->setAlignment(Qt::AlignCenter);
    QFont cf = cjkFont(lbl->font());
    cf.setPointSizeF(7.0);
    lbl->setFont(cf);
    lbl->setStyleSheet(QStringLiteral("color:#c8d6e5;"));
    v->addWidget(lbl, 0, Qt::AlignCenter);

    QString tip = code;
    if (codeMods.contains(code)) {
      tip += QStringLiteral("\n") + codeMods.value(code).join(
                                        QStringLiteral("、"));
    }
    cell->setToolTip(tip);

    m_grid->addWidget(cell, idx / kColumns, idx % kColumns);
    m_cells.insert(code, cell);
    if (activeCodes.contains(code)) m_cellLabels.insert(code, lbl);
    ++idx;
  }

  if (m_summary) {
    m_summary->setText(QStringLiteral("已启用 %1 个 · 时装 %2 项")
                           .arg(enabled.size())
                           .arg(activeCodes.size()));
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
