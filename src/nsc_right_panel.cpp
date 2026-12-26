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
#include <QHBoxLayout>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLayout>
#include <QPixmap>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QSplitter>
#include <QTimer>
#include <QTreeView>
#include <QVBoxLayout>
#include <QVariant>
#include <QVector>

#include "imoinfo.h"
#include "nsc_meta.h"
#include "nsc_roster.h"

namespace {

constexpr int kColumns = 4;
constexpr int kAvatarW = 76;
constexpr int kAvatarH = 86;
constexpr int kAvatarSide = 52;
constexpr int kCostumeSide = 32;

const char* kAvatarOff =
    "#nscAvatarCell{background:transparent;border:1px solid #454f5b;"
    "border-radius:5px;}";
const char* kAvatarActive =
    "#nscAvatarCell{background:#244a63;border:1px solid #4ea8de;"
    "border-radius:5px;}";
const char* kAvatarOn =
    "#nscAvatarCell{background:#d8f3ff;border:2px solid #00a8e8;"
    "border-radius:5px;}";
const char* kCostumeOff =
    "#nscCostumeRow{background:transparent;border:1px solid #333d48;"
    "border-radius:4px;}";
const char* kCostumeMod =
    "#nscCostumeRow{background:#1c3d52;border:1px solid #2f8fc0;"
    "border-radius:4px;}";
const char* kCostumeOn =
    "#nscCostumeRow{background:#d8f3ff;border:1px solid #00a8e8;"
    "border-radius:4px;}";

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

  auto* split = new QSplitter(Qt::Horizontal, this);
  split->setHandleWidth(4);
  split->setChildrenCollapsible(false);

  // 左半：编辑器表单顺序的原版忍者头像 + 底部 ADD 忍者提示。
  m_avatarScroll = new QScrollArea(split);
  m_avatarScroll->setWidgetResizable(true);
  m_avatarScroll->setFrameShape(QFrame::NoFrame);
  m_avatarScroll->setStyleSheet(QStringLiteral("background:transparent;"));
  auto* avatarHost = new QWidget(m_avatarScroll);
  m_avatarGrid = new QGridLayout(avatarHost);
  m_avatarGrid->setContentsMargins(2, 2, 2, 2);
  m_avatarGrid->setHorizontalSpacing(3);
  m_avatarGrid->setVerticalSpacing(3);
  m_avatarGrid->setAlignment(Qt::AlignTop | Qt::AlignLeft);
  m_avatarScroll->setWidget(avatarHost);
  split->addWidget(m_avatarScroll);

  // 右半：选中忍者对应的时装列表。
  m_costumeScroll = new QScrollArea(split);
  m_costumeScroll->setWidgetResizable(true);
  m_costumeScroll->setFrameShape(QFrame::NoFrame);
  m_costumeScroll->setStyleSheet(QStringLiteral("background:transparent;"));
  auto* costumeHost = new QWidget(m_costumeScroll);
  m_costumeBox = new QVBoxLayout(costumeHost);
  m_costumeBox->setContentsMargins(2, 2, 2, 2);
  m_costumeBox->setSpacing(3);
  m_costumeBox->setAlignment(Qt::AlignTop);
  m_costumeScroll->setWidget(costumeHost);
  split->addWidget(m_costumeScroll);

  split->setStretchFactor(0, 2);
  split->setStretchFactor(1, 3);
  split->setSizes({330, 310});
  outer->addWidget(split, 1);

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

void NscRightPanel::scrollToWidget(QScrollArea* area, QWidget* w,
                                   QLayout* layout)
{
  if (!area || !w) return;
  if (layout) layout->activate();
  const int target = qMax(0, w->y() -
                               (area->viewport()->height() - w->height()) / 2);
  area->verticalScrollBar()->setValue(target);
  area->ensureWidgetVisible(w, 0, 0);
}

void NscRightPanel::highlight(const QSet<QString>& codes)
{
  QString firstAvatar;
  for (const QString& code : m_avatarOrder) {
    auto it = m_avatars.constFind(code);
    if (it == m_avatars.constEnd()) continue;
    bool hit = false;
    for (const QString& c : codes) {
      if (sameNinja(c, code)) { hit = true; break; }
    }
    if (hit) {
      it.value()->setStyleSheet(QLatin1String(kAvatarOn));
      if (firstAvatar.isEmpty()) firstAvatar = code;
    } else {
      it.value()->setStyleSheet(QLatin1String(
          m_activeCodes.contains(code) ? kAvatarActive : kAvatarOff));
    }
  }
  if (!firstAvatar.isEmpty()) m_selectedCode = firstAvatar;
  buildCostumes();
}

void NscRightPanel::scrollToCodes(const QSet<QString>& codes)
{
  QString firstAvatar, firstCostume;
  for (const QString& code : m_avatarOrder) {
    if (firstAvatar.isEmpty()) {
      for (const QString& c : codes) {
        if (sameNinja(c, code)) { firstAvatar = code; break; }
      }
    }
  }
  for (const QString& key : m_costumeOrder) {
    const QString code = m_costumeCodes.value(key);
    for (const QString& c : codes) {
      if (c == code || (c.size() == 4 && sameNinja(c, code))) {
        if (firstCostume.isEmpty()) firstCostume = key;
        break;
      }
    }
  }
  if (!firstAvatar.isEmpty()) {
    QWidget* w = m_avatars.value(firstAvatar);
    scrollToWidget(m_avatarScroll, w, m_avatarGrid);
    QTimer::singleShot(0, this, [this, firstAvatar]() {
      scrollToWidget(m_avatarScroll, m_avatars.value(firstAvatar), m_avatarGrid);
    });
  }
  if (!firstCostume.isEmpty()) {
    QWidget* w = m_costumes.value(firstCostume);
    scrollToWidget(m_costumeScroll, w, m_costumeBox);
    QTimer::singleShot(0, this, [this, firstCostume]() {
      scrollToWidget(m_costumeScroll, m_costumes.value(firstCostume), m_costumeBox);
    });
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
      m_selectedCode = it.key();
      highlight({it.key()});
      m_suppressSelectMod = true;
      selectCodeInModList(it.key(), false);
      m_suppressSelectMod = false;
    }
    if (dbl) {
      m_suppressSelectMod = true;
      selectCodeInModList(it.key(), true);
      m_suppressSelectMod = false;
    }
    return true;
  }
  for (auto it = m_costumes.constBegin(); it != m_costumes.constEnd(); ++it) {
    if (it.value() != obj) continue;
    if (press) {
      for (auto c = m_costumes.constBegin(); c != m_costumes.constEnd(); ++c) {
        const QString code = m_costumeCodes.value(c.key());
        c.value()->setStyleSheet(QLatin1String(
            m_codeMods.contains(code) ? kCostumeMod : kCostumeOff));
      }
      it.value()->setStyleSheet(QLatin1String(kCostumeOn));
    }
    if (press || dbl) {
      m_suppressSelectMod = true;
      selectCodeInModList(m_costumeCodes.value(it.key()), dbl);
      m_suppressSelectMod = false;
    }
    return true;
  }
  return QWidget::eventFilter(obj, event);
}

QWidget* NscRightPanel::costumeRow(const QString& code, const QString& title,
                                   int page, int slot,
                                   const QSet<QString>& iconCodes)
{
  const QStringList owners = ownersForCode(code);
  const bool modded = !owners.isEmpty();
  auto* row = new QFrame();
  row->setObjectName(QStringLiteral("nscCostumeRow"));
  row->setStyleSheet(QLatin1String(modded ? kCostumeMod : kCostumeOff));
  row->setCursor(modded ? Qt::PointingHandCursor : Qt::ArrowCursor);
  row->installEventFilter(this);
  auto* h = new QHBoxLayout(row);
  h->setContentsMargins(4, 2, 4, 2);
  h->setSpacing(5);

  auto* img = new QLabel(row);
  img->setFixedSize(kCostumeSide, kCostumeSide);
  img->setAlignment(Qt::AlignCenter);
  const QString iconPath = iconForCode(code, iconCodes);
  if (!iconPath.isEmpty()) {
    const QPixmap pm(iconPath);
    if (!pm.isNull()) {
      img->setPixmap(pm.scaled(kCostumeSide, kCostumeSide,
                               Qt::KeepAspectRatio, Qt::SmoothTransformation));
    }
  }
  h->addWidget(img);

  auto* lbl = new QLabel(elideText(title + QStringLiteral("  ") + code,
                                   18, cjkFont(font())), row);
  lbl->setFont(cjkFont(lbl->font()));
  lbl->setStyleSheet(QStringLiteral("color:#d4e0ec;font-size:8pt;"));
  h->addWidget(lbl, 1);

  auto* src = new QLabel(modded ? QStringLiteral("模组") : QStringLiteral("原版"), row);
  src->setFont(cjkFont(src->font()));
  src->setStyleSheet(modded ? QStringLiteral("color:#7fd1ff;font-size:7pt;")
                            : QStringLiteral("color:#7f8fa0;font-size:7pt;"));
  h->addWidget(src);

  QString tip = code;
  if (page >= 0) tip += QStringLiteral(" · 第%1页 格%2").arg(page + 1).arg(slot);
  if (modded) tip += QStringLiteral("\n") + owners.join(QStringLiteral("、"));
  else tip += QStringLiteral("\n原版时装");
  row->setToolTip(tip);
  return row;
}

void NscRightPanel::buildCostumes()
{
  while (QLayoutItem* item = m_costumeBox->takeAt(0)) {
    if (QWidget* w = item->widget()) w->deleteLater();
    delete item;
  }
  m_costumes.clear();
  m_costumeOrder.clear();
  m_costumeCodes.clear();
  const QSet<QString> iconCodes =
      property("nscIconCodes").value<QSet<QString>>();
  const QList<nsc::Roster::VanillaRow> vanilla =
      nsc::Roster::vanillaRows(m_game);

  if (m_selectedCode.isEmpty()) {
    auto* hint = new QLabel(QStringLiteral("选择左侧忍者查看其时装"), this);
    hint->setFont(cjkFont(hint->font()));
    hint->setStyleSheet(QStringLiteral("color:#7f8fa0;font-size:8pt;"));
    m_costumeBox->addWidget(hint);
    return;
  }

  QSet<QString> seen;
  for (const auto& row : vanilla) {
    const QString code = QString::fromLatin1(row.code).trimmed().toLower();
    if (!validCode(code) || !sameNinja(code, m_selectedCode)) continue;
    const QString key = QStringLiteral("%1#%2").arg(code).arg(row.costume);
    seen.insert(code);
    auto* cell = costumeRow(code, QStringLiteral("时装%1").arg(row.costume),
                            row.page, row.slot, iconCodes);
    m_costumeBox->addWidget(cell);
    m_costumes.insert(key, cell);
    m_costumeCodes.insert(key, code);
    m_costumeOrder.append(key);
  }
  QStringList extras;
  for (const QString& code : m_activeCodes) {
    if (sameNinja(code, m_selectedCode) && !seen.contains(code)) {
      extras.append(code);
    }
  }
  extras.sort();
  for (const QString& code : extras) {
    const QString key = code + QStringLiteral("#mod");
    auto* cell = costumeRow(code, QStringLiteral("模组时装"), -1, -1, iconCodes);
    m_costumeBox->addWidget(cell);
    m_costumes.insert(key, cell);
    m_costumeCodes.insert(key, code);
    m_costumeOrder.append(key);
  }
  m_costumeBox->addStretch(1);
}

void NscRightPanel::buildRoster()
{
  while (QLayoutItem* item = m_avatarGrid->takeAt(0)) {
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

    m_avatarGrid->addWidget(cell, index / kColumns, index % kColumns);
    m_avatars.insert(code, cell);
    m_avatarOrder.append(code);
  };

  int idx = 0;
  for (const QString& code : baseCodes) {
    addAvatar(code, idx++, false);
  }
  if (!addList.isEmpty()) {
    auto* sep = new QLabel(QStringLiteral("— 启用的 ADD 忍者 —"), this);
    sep->setFont(cjkFont(sep->font()));
    sep->setStyleSheet(QStringLiteral("color:#7fd1ff;font-size:8pt;"));
    m_avatarGrid->addWidget(sep, idx / kColumns, 0, 1, kColumns);
    ++idx;
    for (const QString& code : addList) {
      addAvatar(code, idx++, true);
    }
  }

  if (m_summary) {
    m_summary->setText(
        QStringLiteral("已启用 %1 个 · 原版忍者 %2 位 · 启用 ADD 忍者 %3 位 · 时装 %4 项")
            .arg(m_enabledNames.size())
            .arg(baseCodes.size())
            .arg(addList.size())
            .arg(vanilla.size()));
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
  scrollToCodes(codes);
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
  if (m_selectedCode.isEmpty() || !m_avatars.contains(m_selectedCode)) {
    if (!m_avatarOrder.isEmpty()) m_selectedCode = m_avatarOrder.first();
  }
  buildCostumes();
  if (!old.isEmpty() &&
      QFileInfo(modsDir() + QLatin1Char('/') + old).isDir()) {
    m_currentMod.clear();
    selectMod(old);
  }
}
