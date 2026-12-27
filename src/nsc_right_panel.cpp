#include "nsc_right_panel.h"
#include "nsc_i18n.h"

#include <QAbstractItemModel>
#include <QAbstractItemView>
#include <QDir>
#include <QDirIterator>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFrame>
#include <QGridLayout>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLayout>
#include <QPixmap>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QTreeView>
#include <QVBoxLayout>
#include <QVariant>

#include "imoinfo.h"
#include "nsc_meta.h"
#include "nsc_roster.h"

namespace {

constexpr int kColumns = 6;
constexpr int kAvatarW = 76;
constexpr int kAvatarH = 86;
constexpr int kAvatarSide = 52;

const char* kAvatarOff =
    "#nscAvatarCell{background:transparent;border:1px solid #454f5b;"
    "border-radius:5px;}";
const char* kAvatarActive =
    "#nscAvatarCell{background:#244a63;border:1px solid #4ea8de;"
    "border-radius:5px;}";
const char* kAvatarOn =
    "#nscAvatarCell{background:#d8f3ff;border:2px solid #00a8e8;"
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

bool sameNinja(const QString& a, const QString& b)
{
  return a.size() >= 4 && b.size() >= 4 &&
         a.left(4).compare(b.left(4), Qt::CaseInsensitive) == 0;
}

}  // namespace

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
  auto* host = new QWidget(m_scroll);
  m_grid = new QGridLayout(host);
  m_grid->setContentsMargins(2, 2, 2, 2);
  m_grid->setHorizontalSpacing(3);
  m_grid->setVerticalSpacing(3);
  m_grid->setAlignment(Qt::AlignTop | Qt::AlignLeft);
  m_scroll->setWidget(host);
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
  setProperty("nscIconCodes", QVariant::fromValue(iconCodes));

  for (const auto& row : nsc::Roster::vanillaRows(m_game)) {
    const QString code = QString::fromLatin1(row.code).trimmed().toLower();
    if (validCode(code)) m_allCodes.insert(code);
  }

  m_timer = new QTimer(this);
  m_timer->setInterval(2000);
  connect(m_timer, &QTimer::timeout, this, &NscRightPanel::tick);
  m_timer->start();

  refresh();
}

QString NscRightPanel::modKind(const QString& modDir)
{
  QFile f(modDir + QStringLiteral("/nsc_mod.json"));
  if (!f.open(QIODevice::ReadOnly)) return QString();
  const QByteArray b = f.readAll();
  f.close();
  const int k = b.indexOf("\"kind\"");
  if (k < 0) return QString();
  const int c = b.indexOf(':', k + 6);
  const int q1 = b.indexOf('"', c + 1);
  const int q2 = b.indexOf('"', q1 + 1);
  if (c < 0 || q1 < 0 || q2 <= q1) return QString();
  return QString::fromUtf8(b.mid(q1 + 1, q2 - q1 - 1)).trimmed().toLower();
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

  QDirIterator it(modDir, QStringList{QStringLiteral("characterSelectParam.xfbin")},
                  QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
  while (it.hasNext()) {
    const QString p = it.next();
    if (!p.contains(QStringLiteral("/select/"), Qt::CaseInsensitive)) continue;
    for (const QString& code : nsc::Roster::readSelectParamCodes(p)) {
      addCode(code);
    }
  }

  for (const QString& cfg : {QStringLiteral("mod_config.ini"),
                             QStringLiteral("stage_config.ini")}) {
    const QString p = modDir + QLatin1Char('/') + cfg;
    if (!QFileInfo::exists(p)) continue;
    const QString cc = nsc::Roster::modCharacode(p);
    for (const QString& part : cc.split(QLatin1Char(','))) addCode(part);
  }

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

  static const QRegularExpression kBaseRe(
      QStringLiteral("^([0-9][a-z]{3})"), QRegularExpression::CaseInsensitiveOption);
  for (const QString& sub : {QStringLiteral("spc"), QStringLiteral("spcload")}) {
    const QDir d(modDir + QLatin1Char('/') + sub);
    if (!d.exists()) continue;
    for (const QString& f : d.entryList(QDir::Files | QDir::Hidden)) {
      const auto m = kBaseRe.match(f);
      if (!m.hasMatch()) continue;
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
      if (!matched) out.insert(base);
    }
  }

  return out;
}

QStringList NscRightPanel::ownersForCode(const QString& code) const
{
  QStringList owners = m_codeMods.value(code);
  if (owners.isEmpty() && code.size() >= 4) {
    const QString base = code.left(4);
    for (auto it = m_codeMods.constBegin(); it != m_codeMods.constEnd(); ++it) {
      if (it.key().startsWith(base)) {
        for (const QString& m : it.value()) {
          if (!owners.contains(m)) owners.append(m);
        }
      }
    }
  }
  return owners;
}

void NscRightPanel::scrollToAvatar(const QString& code)
{
  auto it = m_avatars.constFind(code);
  if (it == m_avatars.constEnd() || !m_scroll) return;
  QWidget* cell = it.value();
  if (m_grid) m_grid->activate();
  const int target = qMax(0, cell->y() -
                               (m_scroll->viewport()->height() -
                                cell->height()) / 2);
  m_scroll->verticalScrollBar()->setValue(target);
  m_scroll->ensureWidgetVisible(cell, 0, 0);
}

void NscRightPanel::highlight(const QSet<QString>& codes)
{
  for (const QString& code : m_avatarOrder) {
    auto it = m_avatars.constFind(code);
    if (it == m_avatars.constEnd()) continue;
    bool hit = false;
    for (const QString& c : codes) {
      if (sameNinja(c, code)) { hit = true; break; }
    }
    it.value()->setStyleSheet(QLatin1String(
        hit ? kAvatarOn
            : (m_activeCodes.contains(code) ? kAvatarActive : kAvatarOff)));
  }
}

void NscRightPanel::selectCodeInModList(const QString& code, bool scroll)
{
  if (!m_modView || !m_modView->model()) return;
  const QStringList owners = ownersForCode(code);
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
    if (scroll) {
      m_modView->scrollTo(hit, QAbstractItemView::PositionAtCenter);
    }
    if (m_modView->selectionModel()) {
      m_modView->selectionModel()->setCurrentIndex(
          hit, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    }
    return;
  }
}

bool NscRightPanel::eventFilter(QObject* obj, QEvent* event)
{
  const bool press = event->type() == QEvent::MouseButtonPress;
  const bool dbl = event->type() == QEvent::MouseButtonDblClick;
  if (!press && !dbl) return QWidget::eventFilter(obj, event);

  for (auto it = m_avatars.constBegin(); it != m_avatars.constEnd(); ++it) {
    if (it.value() != obj) continue;
    if (press) {
      highlight({it.key()});
      m_suppressSelectMod = true;
      selectCodeInModList(it.key(), false);
      m_suppressSelectMod = false;
    }
    if (dbl) {
      scrollToAvatar(it.key());
      m_suppressSelectMod = true;
      selectCodeInModList(it.key(), true);
      m_suppressSelectMod = false;
    }
    return true;
  }
  return QWidget::eventFilter(obj, event);
}

void NscRightPanel::buildRoster()
{
  while (QLayoutItem* item = m_grid->takeAt(0)) {
    if (QWidget* w = item->widget()) w->deleteLater();
    delete item;
  }
  m_avatars.clear();
  m_avatarOrder.clear();
  m_codeMods.clear();
  m_activeCodes.clear();
  const QSet<QString> iconCodes =
      property("nscIconCodes").value<QSet<QString>>();
  const QList<nsc::Roster::VanillaRow> vanilla =
      nsc::Roster::vanillaRows(m_game);

  QSet<QString> vanillaBases;
  QStringList baseCodes;
  for (const auto& row : vanilla) {
    if (row.costume != 0) continue;
    const QString code = QString::fromLatin1(row.code).trimmed().toLower();
    if (!validCode(code)) continue;
    if (!vanillaBases.contains(code.left(4))) {
      vanillaBases.insert(code.left(4));
      baseCodes.append(code);
    }
  }

  const QString mdir = modsDir();
  m_enabledNames = enabledMods(modlistPath());
  QSet<QString> addCodes;
  for (const QString& name : m_enabledNames) {
    const QString modDir = mdir + QLatin1Char('/') + name;
    if (!QFileInfo(modDir).isDir()) continue;
    const QSet<QString> codes = codesForMod(modDir);
    m_activeCodes.unite(codes);
    for (const QString& code : codes) {
      if (!m_codeMods[code].contains(name)) m_codeMods[code].append(name);
      if (modKind(modDir) == QLatin1String("add")) addCodes.insert(code);
    }
  }
  for (const QString& code : iconCodes) {
    if (!vanillaBases.contains(code.left(4))) addCodes.insert(code);
  }
  QStringList addList;
  for (const QString& code : addCodes) {
    if (vanillaBases.contains(code.left(4))) continue;
    const QString base = code.left(4);
    if (!addList.contains(base)) addList.append(base);
  }
  addList.sort();

  auto addAvatar = [&](const QString& code, int index, bool isAdd) {
    auto* cell = new QFrame();
    cell->setObjectName(QStringLiteral("nscAvatarCell"));
    cell->setFixedSize(kAvatarW, kAvatarH);
    cell->setStyleSheet(QLatin1String(kAvatarOff));
    cell->setCursor(Qt::PointingHandCursor);
    cell->installEventFilter(this);
    auto* v = new QVBoxLayout(cell);
    v->setContentsMargins(2, 2, 2, 2);
    v->setSpacing(1);

    auto* img = new QLabel(cell);
    img->setFixedSize(kAvatarSide, kAvatarSide);
    img->setAlignment(Qt::AlignCenter);
    const QString iconPath =
        iconForCode(isAdd ? code + QStringLiteral("00") : code, iconCodes);
    if (!iconPath.isEmpty()) {
      const QPixmap pm(iconPath);
      if (!pm.isNull()) {
        img->setPixmap(pm.scaled(kAvatarSide, kAvatarSide, Qt::KeepAspectRatio,
                                 Qt::SmoothTransformation));
      }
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
    const QStringList owners = ownersForCode(code);
    if (!owners.isEmpty()) tip += QStringLiteral("\n") + owners.join(QStringLiteral("、"));
    cell->setToolTip(tip);

    m_grid->addWidget(cell, index / kColumns, index % kColumns);
    m_avatars.insert(code, cell);
    m_avatarOrder.append(code);
  };

  int idx = 0;
  for (const QString& code : baseCodes) addAvatar(code, idx++, false);
  for (const QString& code : addList) addAvatar(code, idx++, true);

  if (m_summary) {
    const QString text =
        nscUiChinese()
            ? QStringLiteral("已启用 %1 个 · 原版忍者 %2 位 · 启用 ADD 忍者 %3 位")
                  .arg(m_enabledNames.size())
                  .arg(baseCodes.size())
                  .arg(addList.size())
            : QStringLiteral("%1 enabled · %2 vanilla ninjas · %3 ADD ninjas")
                  .arg(m_enabledNames.size())
                  .arg(baseCodes.size())
                  .arg(addList.size());
    m_summary->setText(text);
  }
}

void NscRightPanel::selectMod(const QString& modName)
{
  if (m_suppressSelectMod) {
    m_currentMod = modName;
    return;
  }
  if (modName == m_currentMod) return;
  m_currentMod = modName;
  const QString modDir = modsDir() + QLatin1Char('/') + modName;
  const QSet<QString> codes =
      modName.isEmpty() ? QSet<QString>() : codesForMod(modDir);
  highlight(codes);
}

void NscRightPanel::scrollToMod(const QString& modName)
{
  const QString modDir = modsDir() + QLatin1Char('/') + modName;
  const QSet<QString> codes =
      modName.isEmpty() ? QSet<QString>() : codesForMod(modDir);
  highlight(codes);
  for (const QString& code : m_avatarOrder) {
    for (const QString& c : codes) {
      if (sameNinja(c, code)) {
        scrollToAvatar(code);
        QTimer::singleShot(0, this, [this, code]() { scrollToAvatar(code); });
        return;
      }
    }
  }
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
  const int scrollPos = m_scroll && m_scroll->verticalScrollBar()
                            ? m_scroll->verticalScrollBar()->value()
                            : 0;
  buildRoster();
  if (m_scroll && m_scroll->verticalScrollBar()) {
    m_scroll->verticalScrollBar()->setValue(scrollPos);
  }
  if (!old.isEmpty() &&
      QFileInfo(modsDir() + QLatin1Char('/') + old).isDir()) {
    m_currentMod.clear();
    selectMod(old);
  }
}
