#include "nsc_gallery.h"

#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include "imoinfo.h"
#include "nsc_meta.h"

namespace {

constexpr int kCardWidth = 356;
constexpr int kCardHeight = 128;
constexpr int kCoverSide = 108;

/// modlist.txt 里以 '+' 开头 = 已启用。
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

/// 单个文件"移入" cache：源存在则移动到目标，源不再保留。
/// 同盘 rename；跨盘先 copy 再 remove。目标已存在时先覆盖。
static void moveIntoCache(const QString& src, const QString& dst)
{
  if (!QFileInfo::exists(src)) return;
  if (QFileInfo::exists(dst)) QFile::remove(dst);
  if (QFile::rename(src, dst)) return;
  if (QFile::copy(src, dst)) QFile::remove(src);
}

/// 自动检测 mod_config.ini / mod_icon.png，有就移动进 cache（源删除）。
/// 其余展示图片（*.png / *.jpg / *.jpeg）按原名复制进 cache。
/// 不生成/复制 thumbnail.png（用户明确不要）；不碰 nsc_mod.json（加载判据）。
/// 返回 cache 目录。
QString harvestMod(const QString& modDir, const QString& cacheRoot)
{
  const QString cacheDir =
      cacheRoot + QLatin1Char('/') + sanitizeKey(QFileInfo(modDir).fileName());
  QDir().mkpath(cacheDir);

  // 1) mod_config.ini：检测到就移动进 cache，源不保留。
  moveIntoCache(modDir + QStringLiteral("/mod_config.ini"),
                cacheDir + QStringLiteral("/mod_config.ini"));

  // 2) mod_icon.png：检测到就移动进 cache，源不保留。
  moveIntoCache(modDir + QStringLiteral("/mod_icon.png"),
                cacheDir + QStringLiteral("/mod_icon.png"));

  // 3) 舞台模组展示资产：stage_preview.png（封面）+ stage_config.ini（介绍），
  // 一律移入 cache，源不保留。
  moveIntoCache(modDir + QStringLiteral("/stage_preview.png"),
                cacheDir + QStringLiteral("/stage_preview.png"));
  moveIntoCache(modDir + QStringLiteral("/stage_config.ini"),
                cacheDir + QStringLiteral("/stage_config.ini"));

  // 4) 其余展示图片：*.png / *.jpg / *.jpeg，按原名复制进 cache。
  // 不生成/复制 thumbnail.png；不碰 nsc_mod.json。
  for (const QString& src : nsc::shallowGalleryImages(modDir)) {
    const QString name = QFileInfo(src).fileName();
    // 已被上面显式移入的不再重复复制。
    if (name.compare(QStringLiteral("mod_icon.png"), Qt::CaseInsensitive) == 0 ||
        name.compare(QStringLiteral("stage_preview.png"), Qt::CaseInsensitive) == 0)
      continue;
    const QString dst = cacheDir + QLatin1Char('/') + name;
    if (!QFileInfo::exists(dst)) {
      QFile::copy(src, dst);
    }
  }
  return cacheDir;
}

/// 找卡片封面：优先 mod_icon.* / thumbnail.*，否则 cache 里任意 PNG/JPG/JPEG。
/// 只读 cache，保持原名；不生成缩略图。
QString coverInCache(const QString& cacheDir)
{
  const QDir d(cacheDir);
  const QStringList files =
      d.entryList(QStringList{QStringLiteral("*.png"), QStringLiteral("*.jpg"),
                              QStringLiteral("*.jpeg")},
                  QDir::Files | QDir::Readable, QDir::Name);
  const QStringList preferred{
      QStringLiteral("mod_icon.png"), QStringLiteral("mod_icon.jpg"),
      QStringLiteral("mod_icon.jpeg"), QStringLiteral("thumbnail.png"),
      QStringLiteral("thumbnail.jpg"), QStringLiteral("thumbnail.jpeg")};
  for (const QString& name : preferred) {
    for (const QString& f : files) {
      if (f.compare(name, Qt::CaseInsensitive) == 0) {
        return d.absoluteFilePath(f);
      }
    }
  }
  return files.isEmpty() ? QString() : d.absoluteFilePath(files.first());
}

QFont cjkFont(const QFont& base)
{
  QFont f = base;
  // Qt 6.7 无 QFontDatabase::hasFamily；用 families() 模糊匹配（家族名带 foundry 后缀）。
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

/// 图片显示区：显示 cache 中的模组展示图（PNG/JPG/JPEG），无滚轮预览、无多图查看器。
class PhotoLabel : public QLabel
{
 public:
  explicit PhotoLabel(const QString& iconPath, QWidget* parent = nullptr)
      : QLabel(parent)
  {
    setFixedSize(kCoverSide, kCoverSide);
    setAlignment(Qt::AlignCenter);
    setStyleSheet(QStringLiteral("background:#f2f5f9;border-radius:6px;"));
    const QPixmap pix(iconPath);
    if (!pix.isNull()) {
      setPixmap(pix.scaled(kCoverSide, kCoverSide, Qt::KeepAspectRatio,
                           Qt::SmoothTransformation));
    }
  }
};

/// 单张卡片：左侧模组图片，右侧介绍（读 cache 的 mod_config.ini）。
QWidget* buildCard(const QString& folderName, const QString& iconPath,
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

  if (!iconPath.isEmpty()) {
    auto* img = new PhotoLabel(iconPath, card);
    img->setToolTip(folderName);
    h->addWidget(img, 0, Qt::AlignTop);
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
  if (!info.author.isEmpty()) parts << info.author;
  if (!info.version.isEmpty()) parts << QStringLiteral("v") + info.version;
  if (!info.lastUpdate.isEmpty()) parts << info.lastUpdate;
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

  // 缓存文件夹与已安装模组严格同步：每个模组一个同名文件夹（空的也建），
  // 已卸载的空文件夹清理；展示统一读 cache，图片/介绍原名不变。
  nsc::syncGalleryCacheFolders(mdir);

  int shown = 0;

  for (const QString& name : enabled) {
    const QString modDir = mdir + QLatin1Char('/') + name;
    if (!QFileInfo(modDir).isDir()) {
      continue;
    }

    // 把介绍/模组图片移进 cache；显示统一读 cache。
    const QString cacheDir = harvestMod(modDir, cache);
    const QString icon = coverInCache(cacheDir);

    nsc::ModInfo info;
    const QString cachedIni = cacheDir + QStringLiteral("/mod_config.ini");
    if (QFileInfo::exists(cachedIni)) {
      nsc::readModInfo(cacheDir, info);
    }

    if (!info.valid() && icon.isEmpty()) {
      continue;  // 不是带介绍/图片的模组（空文件夹只同步，不展示卡片）
    }
    m_row->addWidget(buildCard(name, icon, info));
    ++shown;
  }

  m_row->addStretch(1);
  m_cards = shown;

  if (m_summary) {
    m_summary->setText(QStringLiteral("已启用 %1 个 · 展示 %2 个")
                           .arg(enabled.size())
                           .arg(shown));
  }
}
