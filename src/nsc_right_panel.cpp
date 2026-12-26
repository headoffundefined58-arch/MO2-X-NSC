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
#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>
#include <QScrollArea>
#include <QSplitter>
#include <QTimer>
#include <QVBoxLayout>
#include <QVector>

#include "imoinfo.h"
#include "nsc_meta.h"

namespace {

constexpr int kAvatarColumns = 5;
constexpr int kAvatarW = 78;
constexpr int kAvatarH = 88;
constexpr int kPixmapSide = 56;
constexpr int kCardWidth = 356;
constexpr int kCardHeight = 128;
constexpr int kCoverSide = 108;

const char* kAvatarStyleOff =
    "#nscAvatarCell{background:transparent;border:1px solid #c8d2dc;"
    "border-radius:5px;}";
const char* kAvatarStyleOn =
    "#nscAvatarCell{background:#d8f3ff;border:2px solid #00a8e8;"
    "border-radius:5px;}";
const char* kCardStyleOff =
    "#nscCard{background:#ffffff;border:1px solid #d6dde6;border-radius:6px;}"
    "#nscCard QLabel{background:transparent;}";
const char* kCardStyleOn =
    "#nscCard{background:#d8f3ff;border:2px solid #00a8e8;border-radius:6px;}"
    "#nscCard QLabel{background:transparent;}";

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

NscRightPanel::NscRightPanel(MOBase::IOrganizer* organizer, QWidget* parent)
    : QWidget(parent), m_organizer(organizer)
{
  setObjectName(QStringLiteral("nscRightPanel"));
  auto* outer = new QVBoxLayout(this);
  outer->setContentsMargins(4, 4, 4, 4);
  outer->setSpacing(4);

  m_summary = new QLabel(this);
  m_summary->setFont(cjkFont(m_summary->font()));
  m_summary->setStyleSheet(QStringLiteral("color:#7b8794;font-size:8pt;"));
  outer->addWidget(m_summary);

  auto* splitter = new QSplitter(Qt::Vertical, this);
  splitter->setChildrenCollapsible(false);
  outer->addWidget(splitter, 1);

  // ---- 上：忍者头像网格（编辑器同款资产） ----
  auto* avatarHost = new QWidget(splitter);
  auto* avatarLay = new QVBoxLayout(avatarHost);
  avatarLay->setContentsMargins(0, 0, 0, 0);
  m_avatarScroll = new QScrollArea(avatarHost);
  m_avatarScroll->setWidgetResizable(true);
  m_avatarScroll->setFrameShape(QFrame::NoFrame);
  auto* gridHost = new QWidget(m_avatarScroll);
  m_grid = new QGridLayout(gridHost);
  m_grid->setContentsMargins(2, 2, 2, 2);
  m_grid->setHorizontalSpacing(3);
  m_grid->setVerticalSpacing(3);
  m_grid->setAlignment(Qt::AlignTop | Qt::AlignLeft);
  m_avatarScroll->setWidget(gridHost);
  avatarLay->addWidget(m_avatarScroll, 1);
  splitter->addWidget(avatarHost);

  // ---- 下：原 nsc_gallery 的横向卡片（封面 + 全称 + 介绍） ----
  auto* cardHost = new QWidget(splitter);
  auto* cardLay = new QVBoxLayout(cardHost);
  cardLay->setContentsMargins(0, 0, 0, 0);
  m_cardScroll = new QScrollArea(cardHost);
  m_cardScroll->setWidgetResizable(true);
  m_cardScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  m_cardScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  m_cardScroll->setFrameShape(QFrame::NoFrame);
  m_cardScroll->setStyleSheet(QStringLiteral("background:transparent;"));
  auto* cardContainer = new QWidget(m_cardScroll);
  m_cardRow = new QHBoxLayout(cardContainer);
  m_cardRow->setContentsMargins(2, 2, 2, 2);
  m_cardRow->setSpacing(8);
  m_cardScroll->setWidget(cardContainer);
  cardLay->addWidget(m_cardScroll, 1);
  splitter->addWidget(cardHost);
  splitter->setStretchFactor(0, 3);
  splitter->setStretchFactor(1, 2);
  splitter->setSizes({380, 180});

  buildAvatarGrid();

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

QString NscRightPanel::cacheRoot() const
{
  return QCoreApplication::applicationDirPath() +
         QStringLiteral("/plugins/nsc_gallery_cache");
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

void NscRightPanel::buildAvatarGrid()
{
  while (QLayoutItem* item = m_grid->takeAt(0)) {
    if (QWidget* w = item->widget()) w->deleteLater();
    delete item;
  }
  m_avatarCells.clear();
  m_allCodes.clear();

  const QDir iconDir(QStringLiteral(":/nsc/icons"));
  QStringList files = iconDir.entryList(QStringList{QStringLiteral("*.png")},
                                        QDir::Files, QDir::Name);
  files.removeAll(QStringLiteral("template_icon.png"));
  for (int i = 0; i < files.size(); ++i) {
    const QString code = QFileInfo(files.at(i)).completeBaseName();
    if (code.isEmpty()) continue;
    m_allCodes.insert(code);

    auto* cell = new QFrame();
    cell->setObjectName(QStringLiteral("nscAvatarCell"));
    cell->setFixedSize(kAvatarW, kAvatarH);
    cell->setStyleSheet(QStringLiteral(kAvatarStyleOff));
    auto* v = new QVBoxLayout(cell);
    v->setContentsMargins(2, 2, 2, 2);
    v->setSpacing(1);

    auto* img = new QLabel(cell);
    img->setFixedSize(kPixmapSide, kPixmapSide);
    img->setAlignment(Qt::AlignCenter);
    const QPixmap pm(QStringLiteral(":/nsc/icons/") + files.at(i));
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
    lbl->setStyleSheet(QStringLiteral("color:#1f3b57;"));
    v->addWidget(lbl, 0, Qt::AlignCenter);

    m_grid->addWidget(cell, i / kAvatarColumns, i % kAvatarColumns);
    m_avatarCells.insert(code, cell);
  }
}

QSet<QString> NscRightPanel::codesForMod(const QString& modDir)
{
  const auto cached = m_modCodes.constFind(modDir);
  if (cached != m_modCodes.constEnd()) return cached.value();

  // 头像资源代码形如 <4位characode><2位形态>（如 2pea02）。
  // 精确 6 位优先、4 位基码兜底，避免一个模组误亮整个角色的全部形态。
  struct Candidate {
    QString exact;
    QString prefix;
  };
  QVector<Candidate> candidates;

  const QDir chars(modDir + QStringLiteral("/Characters"));
  if (chars.exists()) {
    for (const QString& d : chars.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
      candidates.append({QString(), d});
    }
  }
  const QDir models(modDir + QStringLiteral("/Models"));
  if (models.exists()) {
    for (const QString& d : models.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
      const int us = d.indexOf(QLatin1Char('_'));
      if (us > 0) {
        const QString base = d.left(us);
        candidates.append({base + d.mid(us + 1), base});
      } else {
        candidates.append({QString(), d});
      }
    }
  }
  for (const QString& sub :
       {QStringLiteral("/ui"), QStringLiteral("/Resources/Files/data/ui")}) {
    QDirIterator it(modDir + sub, QDir::Files | QDir::Hidden,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
      const QString fn = QFileInfo(it.next()).fileName();
      if (fn.startsWith(QStringLiteral("charsel"), Qt::CaseInsensitive) &&
          fn.endsWith(QStringLiteral(".xfbin"), Qt::CaseInsensitive)) {
        const QString base = fn.left(fn.size() - 13);
        if (base.size() == 6) candidates.append({base, base.left(4)});
        else if (base.size() >= 4) candidates.append({QString(), base.left(4)});
      }
    }
  }

  QSet<QString> out;
  for (const Candidate& c : candidates) {
    const QString exact = c.exact.toLower();
    if (!exact.isEmpty() && m_allCodes.contains(exact)) {
      out.insert(exact);
      continue;
    }
    const QString prefix = c.prefix.toLower();
    if (prefix.isEmpty()) continue;
    for (const QString& code : m_allCodes) {
      if (code.startsWith(prefix, Qt::CaseInsensitive)) out.insert(code);
    }
  }
  m_modCodes.insert(modDir, out);
  return out;
}

void NscRightPanel::highlight(const QSet<QString>& codes)
{
  for (auto it = m_avatarCells.constBegin(); it != m_avatarCells.constEnd(); ++it) {
    it.value()->setStyleSheet(
        QStringLiteral(codes.contains(it.key()) ? kAvatarStyleOn : kAvatarStyleOff));
  }
  for (auto it = m_cardCells.constBegin(); it != m_cardCells.constEnd(); ++it) {
    it.value()->setStyleSheet(
        QStringLiteral(it.key() == m_currentMod ? kCardStyleOn : kCardStyleOff));
  }
  for (const QString& code : codes) {
    if (auto it = m_avatarCells.constFind(code); it != m_avatarCells.constEnd()) {
      m_avatarScroll->ensureWidgetVisible(it.value());
      break;
    }
  }
}

QString NscRightPanel::coverInCache(const QString& cacheDir) const
{
  const QDir d(cacheDir);
  const QStringList files =
      d.entryList(QStringList{QStringLiteral("*.png"), QStringLiteral("*.jpg"),
                              QStringLiteral("*.jpeg")},
                  QDir::Files | QDir::Readable, QDir::Name);
  const QStringList preferred{
      QStringLiteral("mod_icon.png"), QStringLiteral("stage_preview.png"),
      QStringLiteral("thumbnail.png"), QStringLiteral("mod_icon.jpg"),
      QStringLiteral("stage_preview.jpg")};
  for (const QString& name : preferred) {
    for (const QString& f : files) {
      if (f.compare(name, Qt::CaseInsensitive) == 0) {
        return d.absoluteFilePath(f);
      }
    }
  }
  return files.isEmpty() ? QString() : d.absoluteFilePath(files.first());
}

void NscRightPanel::buildCards()
{
  while (QLayoutItem* item = m_cardRow->takeAt(0)) {
    if (QWidget* w = item->widget()) w->deleteLater();
    delete item;
  }
  m_cardCells.clear();

  const QString mdir = modsDir();
  const QString cacheRootDir = cacheRoot();
  QDir().mkpath(cacheRootDir);

  for (const QString& name : enabledMods(modlistPath())) {
    const QString modDir = mdir + QLatin1Char('/') + name;
    if (!QFileInfo(modDir).isDir()) continue;
    const QString cacheDir = cacheRootDir + QLatin1Char('/') + sanitizeKey(name);
    nsc::harvestGalleryAssets(modDir);

    const QString cover = coverInCache(cacheDir);
    nsc::ModInfo info;
    nsc::readModInfo(cacheDir, info);
    const bool hasIcon = !cover.isEmpty();
    const bool hasInfo = info.valid();
    if (!hasIcon && !hasInfo) continue;

    auto* card = new QFrame();
    card->setObjectName(QStringLiteral("nscCard"));
    card->setFixedSize(kCardWidth, kCardHeight);
    card->setStyleSheet(QStringLiteral(kCardStyleOff));
    auto* h = new QHBoxLayout(card);
    h->setContentsMargins(8, 8, 8, 8);
    h->setSpacing(9);

    if (hasIcon) {
      auto* img = new QLabel(card);
      img->setFixedSize(kCoverSide, kCoverSide);
      img->setAlignment(Qt::AlignCenter);
      img->setStyleSheet(QStringLiteral("background:#f2f5f9;border-radius:6px;"));
      const QPixmap pix(cover);
      if (!pix.isNull()) {
        img->setPixmap(pix.scaled(kCoverSide, kCoverSide, Qt::KeepAspectRatio,
                                  Qt::SmoothTransformation));
      }
      img->setToolTip(name);
      h->addWidget(img, 0, Qt::AlignTop);
    }

    auto* col = new QVBoxLayout();
    col->setContentsMargins(0, 0, 0, 0);
    col->setSpacing(3);

    auto* title = new QLabel();
    title->setFont(cjkFont(title->font()));
    QFont nf = title->font();
    nf.setBold(true);
    title->setFont(nf);
    title->setText(elideText(info.name.isEmpty() ? name : info.name, 40,
                             title->font()));
    title->setStyleSheet(QStringLiteral("color:#1f3b57;"));
    col->addWidget(title);

    QStringList parts;
    if (!info.author.isEmpty()) parts << info.author;
    if (!info.version.isEmpty()) parts << QStringLiteral("v") + info.version;
    if (!info.lastUpdate.isEmpty()) parts << info.lastUpdate;
    if (!parts.isEmpty()) {
      auto* meta = new QLabel();
      meta->setFont(cjkFont(meta->font()));
      meta->setText(elideText(parts.join(QStringLiteral("  ·  ")), 44,
                              meta->font()));
      meta->setStyleSheet(
          QStringLiteral("color:#2a6fa8;font-weight:bold;font-size:8.5pt;"));
      col->addWidget(meta);
    }

    auto* desc = new QLabel();
    desc->setFont(cjkFont(desc->font()));
    desc->setText(elideText(info.description.isEmpty()
                                ? QStringLiteral("（该模组未附介绍）")
                                : info.description,
                            120, desc->font()));
    desc->setWordWrap(true);
    desc->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    desc->setStyleSheet(QStringLiteral("color:#4a5563;font-size:8.5pt;"));
    col->addWidget(desc, 1);
    h->addLayout(col, 1);

    m_cardRow->addWidget(card);
    m_cardCells.insert(name, card);
  }
  m_cardRow->addStretch(1);
}

void NscRightPanel::selectMod(const QString& modName)
{
  if (modName == m_currentMod) return;
  m_currentMod = modName;
  const QString modDir = modsDir() + QLatin1Char('/') + modName;
  const QSet<QString> codes =
      modName.isEmpty() ? QSet<QString>() : codesForMod(modDir);
  highlight(codes);
  if (m_summary) {
    m_summary->setText(
        QStringLiteral("已选 %1 · 高亮 %2 个忍者代码")
            .arg(modName.isEmpty() ? QStringLiteral("（无）") : modName,
                 QString::number(codes.size())));
  }
  if (auto it = m_cardCells.constFind(modName); it != m_cardCells.constEnd()) {
    m_cardScroll->ensureWidgetVisible(it.value());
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

  const QString mdir = modsDir();
  nsc::syncGalleryCacheFolders(mdir);

  m_modCodes.clear();
  buildCards();

  if (!m_currentMod.isEmpty() &&
      QFileInfo(mdir + QLatin1Char('/') + m_currentMod).isDir()) {
    selectMod(m_currentMod);
  } else {
    m_currentMod.clear();
    highlight({});
    if (m_summary) {
      m_summary->setText(QStringLiteral("已启用 %1 个 · 头像 %2 个")
                             .arg(enabledMods(modlistPath()).size())
                             .arg(m_allCodes.size()));
    }
  }
}
