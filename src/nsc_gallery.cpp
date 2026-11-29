#include "nsc_gallery.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>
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

/// modlist.txt 里以 '+' 开头的行 = 已启用。返回顺序即 MO2 的优先级顺序
/// （文件第一行优先级最高）。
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
  // 部分作者把图放在包内一级子目录里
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

/// 复制到缓存，确认落盘且大小一致后再删原件。失败则保留原件。
/// deleteSource=false 时只复制（thumbnail.png 要给 MO2 的模组列表用）。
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

/// 把模组根目录的封面 / mod_config.ini 收进缓存目录。
/// 返回缓存目录路径（可能为空目录）。
QString harvestMod(const QString& modDir, const QString& cacheRoot)
{
  const QString cacheDir = cacheRoot + QLatin1Char('/') + sanitizeKey(QFileInfo(modDir).fileName());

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

  const QString iniSrc = modDir + QStringLiteral("/mod_config.ini");
  if (coverSrc.isEmpty() && !QFileInfo::exists(iniSrc)) {
    return cacheDir;
  }
  QDir().mkpath(cacheDir);

  if (!coverSrc.isEmpty()) {
    // thumbnail.png 是 MO2 模组列表的图标，只复制不删；mod_icon.png 属于模组自带的预览图，搬走。
    takeOver(coverSrc, cacheDir + QStringLiteral("/cover.png"), coverFromIcon);
  }
  takeOver(iniSrc, cacheDir + QStringLiteral("/mod_config.ini"), true);
  return cacheDir;
}

QString elide(const QString& text, int maxChars)
{
  QString t = text;
  t.replace(QLatin1Char('\r'), QLatin1Char(' '));
  t.replace(QLatin1Char('\n'), QLatin1Char(' '));
  t = t.simplified();
  if (t.size() > maxChars) {
    t = t.left(maxChars) + QStringLiteral("…");
  }
  return t;
}

/// 单张卡片（横向）：封面在左，名称/作者版本/介绍在右。
QWidget* buildCard(const QString& folderName, const QString& coverPath,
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

  if (!coverPath.isEmpty()) {
    QPixmap pix(coverPath);
    if (!pix.isNull()) {
      auto* img = new QLabel();
      img->setFixedSize(kCoverSide, kCoverSide);
      img->setAlignment(Qt::AlignCenter);
      img->setPixmap(pix.scaled(kCoverSide, kCoverSide, Qt::KeepAspectRatio,
                                Qt::SmoothTransformation));
      img->setStyleSheet(
          QStringLiteral("background:#f2f5f9;border-radius:6px;"));
      h->addWidget(img, 0, Qt::AlignTop);
    }
  }

  auto* col = new QVBoxLayout();
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(3);

  auto* name = new QLabel(elide(info.name.isEmpty() ? folderName : info.name, 40));
  QFont f = name->font();
  f.setPointSizeF(f.pointSizeF() + 1.0);
  f.setBold(true);
  name->setFont(f);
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
    auto* meta = new QLabel(elide(parts.join(QStringLiteral("  ·  ")), 44));
    meta->setStyleSheet(
        QStringLiteral("color:#2a6fa8;font-weight:bold;font-size:8.5pt;"));
    col->addWidget(meta);
  }

  auto* desc = new QLabel(elide(info.description.isEmpty()
                                    ? QStringLiteral("（该模组未附介绍）")
                                    : info.description,
                                120));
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
  QFont tf = title->font();
  tf.setBold(true);
  title->setFont(tf);
  title->setStyleSheet(QStringLiteral("color:#1f3b57;"));
  head->addWidget(title);

  m_summary = new QLabel();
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

  // 容器只建一次：refresh() 只重建卡片，避免布局随旧 widget 一起被销毁。
  auto* container = new QWidget();
  container->setStyleSheet(QStringLiteral("background:transparent;"));
  container->setLayout(m_row);
  m_scroll->setWidget(container);

  connect(refreshBtn, &QPushButton::clicked, this, &NscGalleryPanel::refresh);

  // 轮询 modlist.txt 的 mtime，模组启用/排序变化后自动刷新。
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

  // 清空旧卡片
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
    // 先把封面与 mod_config.ini 收进缓存（然后删掉模组里的原件），再读元数据。
    const QString cacheDir = harvestMod(modDir, cache);

    nsc::ModInfo info;
    const QString cachedIni = cacheDir + QStringLiteral("/mod_config.ini");
    if (QFileInfo::exists(cachedIni)) {
      nsc::readModInfo(cacheDir, info);
    } else {
      nsc::readModInfo(modDir, info);
    }

    QString cover = cacheDir + QStringLiteral("/cover.png");
    if (!QFileInfo::exists(cover)) {
      cover = findCover(modDir);
    }

    if (!info.valid() && cover.isEmpty()) {
      continue;  // 不是带元数据的 NSC 模组（普通贴图包等）
    }
    m_row->addWidget(buildCard(name, cover, info));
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
