#include "nsc_gallery.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

#include "imoinfo.h"
#include "nsc_meta.h"

namespace {

constexpr int kCardWidth = 356;
constexpr int kCardHeight = 128;
constexpr int kCoverSide = 108;

/// modlist.txt 里以 '+' 开头的行 = 已启用。返回顺序即 MO2 优先级。
QStringList enabledMods(const QString& modlistPath)
{
  QStringList out;
  QFile f(modlistPath);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return out;
  }
  while (!f.atEnd()) {
    const QString line = QString::fromUtf8(f.readLine()).trimmed();
    if (line.startsWith(QLatin1Char('+'))) {
      const QString name = line.mid(1).trimmed();
      if (!name.isEmpty()) {
        out.append(name);
      }
    }
  }
  return out;
}

QString sanitizeKey(const QString& s)
{
  QString out = s;
  for (const QChar c : {QChar('/'), QChar('\\'), QChar(':'), QChar('*'), QChar('?'),
                        QChar('"'), QChar('<'), QChar('>'), QChar('|')}) {
    out.replace(c, QLatin1Char('_'));
  }
  out = out.trimmed();
  return out.isEmpty() ? QStringLiteral("mod") : out;
}

QString findCover(const QString& modDir)
{
  for (const QString& name :
       {QStringLiteral("mod_icon.png"), QStringLiteral("thumbnail.png")}) {
    const QString p = modDir + QLatin1Char('/') + name;
    if (QFileInfo::exists(p)) {
      return p;
    }
  }
  const QFileInfoList subs =
      QDir(modDir).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
  for (const QFileInfo& s : subs) {
    for (const QString& name :
         {QStringLiteral("mod_icon.png"), QStringLiteral("thumbnail.png")}) {
      const QString p = s.absoluteFilePath() + QLatin1Char('/') + name;
      if (QFileInfo::exists(p)) {
        return p;
      }
    }
  }
  return QString();
}

/// 复制核验后删原件 = 移动。deleteSource=false 时只复制（thumbnail 给 MO2 列表用）。
/// 全程按字节搬运，不做任何图像重建/压缩/重编码。
bool takeOver(const QString& src, const QString& dst, bool deleteSource)
{
  const QFileInfo si(src);
  if (!si.exists() || !si.isFile()) {
    return false;
  }
  if (!QFileInfo::exists(dst) || QFileInfo(dst).size() != si.size()) {
    QFile::remove(dst);
    if (!QFile::copy(src, dst)) {
      return false;
    }
  }
  const QFileInfo di(dst);
  if (!di.exists() || di.size() != si.size() || di.size() <= 0) {
    return false;
  }
  if (deleteSource) {
    QFile::setPermissions(src, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    QFile::remove(src);
  }
  return true;
}

/// 把模组自带的 png（封面 + Screenshots 多图）与 mod_config.ini 搬进 cache。
/// 不重建任何 png，只是从模组目录移动过来。返回 cache 目录。
QString harvestMod(const QString& modDir, const QString& cacheRoot)
{
  const QString cacheDir =
      cacheRoot + QLatin1Char('/') + sanitizeKey(QFileInfo(modDir).fileName());
  QDir().mkpath(cacheDir);

  // mod_config.ini：移动到 cache，画廊与元数据读取都从 cache 走。
  const QString iniSrc = modDir + QStringLiteral("/mod_config.ini");
  takeOver(iniSrc, cacheDir + QStringLiteral("/mod_config.ini"), true);

  const QString photoDir = cacheDir + QStringLiteral("/photos");
  QDir().mkpath(photoDir);

  // 封面：mod_icon.png 属于自带预览图 → 移动；thumbnail.png 是 MO2 列表图标 → 只复制。
  QString coverSrc;
  bool coverFromIcon = false;
  const QString icon = modDir + QStringLiteral("/mod_icon.png");
  if (QFileInfo::exists(icon)) {
    coverSrc = icon;
    coverFromIcon = true;
  } else {
    const QString thumb = modDir + QStringLiteral("/thumbnail.png");
    if (QFileInfo::exists(thumb)) {
      coverSrc = thumb;
    }
  }
  if (!coverSrc.isEmpty()) {
    takeOver(coverSrc, photoDir + QStringLiteral("/000_cover.png"), coverFromIcon);
  }

  // Screenshots/ 里的多张展示图：逐张移动到 cache，供轮播。
  const QDir shots(modDir + QStringLiteral("/Screenshots"));
  if (shots.exists()) {
    const QFileInfoList imgs = shots.entryInfoList(
        QStringList{QStringLiteral("*.png")}, QDir::Files, QDir::Name);
    int i = 1;
    for (const QFileInfo& fi : imgs) {
      const QString dst = photoDir + QLatin1Char('/') +
                          QString::number(i).rightJustified(3, QLatin1Char('0')) +
                          QStringLiteral(".png");
      takeOver(fi.absoluteFilePath(), dst, true);
      ++i;
    }
  }
  return cacheDir;
}

QStringList photosIn(const QString& cacheDir)
{
  QStringList out;
  const QDir d(cacheDir + QStringLiteral("/photos"));
  if (!d.exists()) {
    return out;
  }
  const QFileInfoList imgs = d.entryInfoList(
      QStringList{QStringLiteral("*.png")}, QDir::Files, QDir::Name);
  for (const QFileInfo& fi : imgs) {
    out.append(fi.absoluteFilePath());
  }
  return out;
}

QFont cjkFont(const QFont& base)
{
  QFont f = base;
  // Qt 6.7 没有 QFontDatabase::hasFamily（6.9+ 才有）；用 families() 判断。
  // 家族名常带 foundry 后缀（如 "Microsoft YaHei [Microsoft]"），用 contains 模糊匹配。
  static const QStringList available = QFontDatabase().families();
  static const QStringList candidates{
      QStringLiteral("Microsoft YaHei"), QStringLiteral("微软雅黑"),
      QStringLiteral("Microsoft JhengHei"), QStringLiteral("SimSun"),
      QStringLiteral("Noto Sans CJK SC"), QStringLiteral("Yu Gothic")};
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

/// 按“中文字宽”为单位的像素省略，避免按字符数截断造成多语言乱码/方块。
QString elide(const QString& text, int cjkChars, const QFont& font)
{
  QString t = text;
  t.replace(QLatin1Char('\r'), QLatin1Char(' '));
  t.replace(QLatin1Char('\n'), QLatin1Char(' '));
  t = t.simplified();
  const QFontMetrics fm(font);
  const int charW = fm.horizontalAdvance(QStringLiteral("中"));
  const int maxPx = cjkChars * (charW > 1 ? charW : 1);  // 避开 Windows max 宏
  return fm.elidedText(t, Qt::ElideRight, maxPx);
}

/// 多照片淡入淡出轮播：每 3 秒淡出→换图→淡入。定时器与动画都挂在 img 上随卡片销毁。
void attachCarousel(QLabel* img, const QStringList& photos)
{
  if (photos.size() < 2) {
    return;
  }
  img->setProperty("photoIdx", 0);
  auto* timer = new QTimer(img);
  timer->setInterval(3000);
  QObject::connect(timer, &QTimer::timeout, img, [img, photos]() {
    int idx = img->property("photoIdx").toInt();
    idx = (idx + 1) % photos.size();
    img->setProperty("photoIdx", idx);

    auto* fadeOut = new QPropertyAnimation(img, "windowOpacity");
    fadeOut->setDuration(350);
    fadeOut->setStartValue(1.0);
    fadeOut->setEndValue(0.0);
    QObject::connect(fadeOut, &QPropertyAnimation::finished, img,
                     [img, photos, idx, fadeOut]() {
                       const QPixmap pix(photos.at(idx));
                       if (!pix.isNull()) {
                         img->setPixmap(pix.scaled(kCoverSide, kCoverSide,
                                                   Qt::KeepAspectRatio,
                                                   Qt::SmoothTransformation));
                       }
                       fadeOut->deleteLater();
                       auto* fadeIn = new QPropertyAnimation(img, "windowOpacity");
                       fadeIn->setDuration(350);
                       fadeIn->setStartValue(0.0);
                       fadeIn->setEndValue(1.0);
                       QObject::connect(fadeIn, &QPropertyAnimation::finished,
                                        fadeIn, &QObject::deleteLater);
                       fadeIn->start();
                     });
    fadeOut->start();
  });
  timer->start();
}

/// 单张卡片（横向）：封面在左（多图轮播），名称/作者版本/介绍在右。
QWidget* buildCard(const QString& folderName, const QStringList& photos,
                   const nsc::ModInfo& info)
{
  auto* card = new QFrame();
  card->setObjectName(QStringLiteral("nscCard"));
  card->setFixedSize(kCardWidth, kCardHeight);
  card->setStyleSheet(QStringLiteral(
      "#nscCard{background:#ffffff;border:1px solid #d6dde6;border-radius:8px;}"
      "#nscCard QLabel{background:transparent;}"));
  auto* h = new QHBoxLayout(card);
  h->setContentsMargins(8, 8, 8, 8);
  h->setSpacing(9);

  if (!photos.isEmpty()) {
    const QPixmap first(photos.first());
    if (!first.isNull()) {
      auto* img = new QLabel();
      img->setFixedSize(kCoverSide, kCoverSide);
      img->setAlignment(Qt::AlignCenter);
      img->setPixmap(first.scaled(kCoverSide, kCoverSide, Qt::KeepAspectRatio,
                                  Qt::SmoothTransformation));
      img->setStyleSheet(QStringLiteral("background:#f2f5f9;border-radius:6px;"));
      h->addWidget(img, 0, Qt::AlignTop);
      attachCarousel(img, photos);
    }
  }

  auto* col = new QVBoxLayout();
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(3);

  auto* name = new QLabel();
  name->setFont(cjkFont(name->font()));
  QFont nf = name->font();
  nf.setPointSizeF(nf.pointSizeF() + 1.0);
  nf.setBold(true);
  name->setFont(nf);
  name->setText(elide(info.name.isEmpty() ? folderName : info.name, 40, name->font()));
  name->setStyleSheet(QStringLiteral("color:#1f3b57;"));
  col->addWidget(name);

  QStringList parts;
  if (!info.author.isEmpty()) {
    parts << info.author;
  }
  if (!info.version.isEmpty()) {
    parts << QStringLiteral("v") + info.version;
  }
  if (!info.lastUpdate.isEmpty()) {
    parts << info.lastUpdate;
  }
  if (!parts.isEmpty()) {
    auto* meta = new QLabel();
    meta->setFont(cjkFont(meta->font()));
    meta->setText(elide(parts.join(QStringLiteral("  ·  ")), 44, meta->font()));
    meta->setStyleSheet(
        QStringLiteral("color:#2a6fa8;font-weight:bold;font-size:8.5pt;"));
    col->addWidget(meta);
  }

  auto* desc = new QLabel();
  desc->setFont(cjkFont(desc->font()));
  desc->setText(elide(info.description.isEmpty()
                          ? QStringLiteral("（该模组未附介绍）")
                          : info.description,
                      120, desc->font()));
  desc->setWordWrap(true);
  desc->setAlignment(Qt::AlignTop | Qt::AlignLeft);
  desc->setStyleSheet(QStringLiteral("color:#4a5563;font-size:8.5pt;"));
  col->addWidget(desc, 1);

  h->addLayout(col, 1);
  return card;
}

}  // namespace

NscGalleryPanel::NscGalleryPanel(MOBase::IOrganizer* organizer, QWidget* parent)
    : QWidget(parent), m_organizer(organizer)
{
  setObjectName(QStringLiteral("nscGalleryPanel"));
  setMinimumHeight(148);
  setMaximumHeight(176);

  auto* outer = new QVBoxLayout(this);
  outer->setContentsMargins(8, 4, 8, 4);
  outer->setSpacing(3);

  auto* head = new QHBoxLayout();
  head->setContentsMargins(0, 0, 0, 0);
  head->setSpacing(8);

  auto* title = new QLabel(QStringLiteral("NSC 模组画廊"));
  title->setFont(cjkFont(title->font()));
  QFont tf = title->font();
  tf.setBold(true);
  title->setFont(tf);
  title->setStyleSheet(QStringLiteral("color:#1f3b57;"));
  head->addWidget(title);

  m_summary = new QLabel();
  m_summary->setFont(cjkFont(m_summary->font()));
  m_summary->setStyleSheet(QStringLiteral("color:#7b8794;font-size:8.5pt;"));
  head->addWidget(m_summary);

  head->addStretch(1);

  auto* refreshBtn = new QPushButton(QStringLiteral("刷新"));
  refreshBtn->setFixedHeight(20);
  refreshBtn->setCursor(Qt::PointingHandCursor);
  head->addWidget(refreshBtn);
  outer->addLayout(head);

  m_scroll = new QScrollArea();
  m_scroll->setWidgetResizable(true);
  m_scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  m_scroll->setFrameShape(QFrame::NoFrame);
  m_scroll->setStyleSheet(QStringLiteral("background:transparent;"));
  outer->addWidget(m_scroll, 1);

  m_row = new QHBoxLayout();
  m_row->setContentsMargins(2, 2, 2, 2);
  m_row->setSpacing(8);

  auto* container = new QWidget();
  container->setStyleSheet(QStringLiteral("background:transparent;"));
  container->setLayout(m_row);
  m_scroll->setWidget(container);

  connect(refreshBtn, &QPushButton::clicked, this, &NscGalleryPanel::refresh);

  m_timer = new QTimer(this);
  m_timer->setInterval(2500);
  connect(m_timer, &QTimer::timeout, this, &NscGalleryPanel::tick);
  m_timer->start();

  refresh();
}

QString NscGalleryPanel::modsDir() const
{
  return m_organizer ? m_organizer->basePath() + QStringLiteral("/mods") : QString();
}

QString NscGalleryPanel::modlistPath() const
{
  if (!m_organizer) {
    return QString();
  }
  return m_organizer->basePath() + QStringLiteral("/profiles/") +
         m_organizer->profileName() + QStringLiteral("/modlist.txt");
}

QString NscGalleryPanel::cacheRoot() const
{
  return QCoreApplication::applicationDirPath() +
         QStringLiteral("/plugins/nsc_gallery_cache");
}

void NscGalleryPanel::tick()
{
  const QString p = modlistPath();
  const QFileInfo fi(p);
  const QString stamp = fi.exists()
                            ? QString::number(fi.lastModified().toMSecsSinceEpoch())
                            : QStringLiteral("<missing>");
  if (stamp != m_lastStamp) {
    m_lastStamp = stamp;
    refresh();
  }
}

void NscGalleryPanel::refresh()
{
  if (!m_row || !m_scroll) {
    return;
  }
  const QString mlPath = modlistPath();
  const QFileInfo ml(mlPath);
  m_lastStamp = ml.exists()
                    ? QString::number(ml.lastModified().toMSecsSinceEpoch())
                    : QStringLiteral("<missing>");

  while (QLayoutItem* item = m_row->takeAt(0)) {
    if (QWidget* w = item->widget()) {
      w->deleteLater();
    }
    delete item;
  }

  const QString mdir = modsDir();
  const QString cache = cacheRoot();
  QDir().mkpath(cache);
  const QStringList enabled = enabledMods(mlPath);
  int shown = 0;

  for (const QString& name : enabled) {
    const QString modDir = mdir + QLatin1Char('/') + name;
    if (!QFileInfo(modDir).isDir()) {
      continue;
    }
    // 把模组自带的 png/ini 搬进 cache（不重建），再读元数据与照片。
    const QString cacheDir = harvestMod(modDir, cache);

    nsc::ModInfo info;
    const QString cachedIni = cacheDir + QStringLiteral("/mod_config.ini");
    if (QFileInfo::exists(cachedIni)) {
      nsc::readModInfo(cacheDir, info);
    } else {
      nsc::readModInfo(modDir, info);
    }

    QStringList photos = photosIn(cacheDir);
    if (photos.isEmpty()) {
      const QString c = findCover(modDir);
      if (!c.isEmpty()) {
        photos.append(c);
      }
    }

    if (!info.valid() && photos.isEmpty()) {
      continue;  // 不是带元数据/封面的模组
    }
    m_row->addWidget(buildCard(name, photos, info));
    ++shown;
  }

  m_row->addStretch(1);
  m_cards = shown;

  if (m_summary) {
    m_summary->setText(QStringLiteral("已启用 %1 个 · 展示 %2 个带封面/介绍")
                           .arg(enabled.size())
                           .arg(shown));
  }
}
