#include "nsc_gallery.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QPropertyAnimation>
#include <QLabel>
#include <QMouseEvent>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QTimer>
#include <QToolTip>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>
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

/// 已知“游戏数据/内容”目录：不算展示图文件夹，不往下钻。
const QSet<QString>& dataDirNames()
{
  static const QSet<QString> names{
      QStringLiteral("characters"), QStringLiteral("models"),
      QStringLiteral("resources"), QStringLiteral("files"),
      QStringLiteral("data"), QStringLiteral("data_win32"),
      QStringLiteral("spc"), QStringLiteral("spcload"),
      QStringLiteral("ui"), QStringLiteral("sound"),
      QStringLiteral("message"), QStringLiteral("duel"),
      QStringLiteral("sim"), QStringLiteral("system"),
      QStringLiteral("rpg"), QStringLiteral("flash"),
      QStringLiteral("movie"), QStringLiteral("music"),
      QStringLiteral("gamedata"), QStringLiteral("backup")};
  return names;
}

/// 复制校验后按需删源 = 移动。按字节搬运，不重建/压缩/重编码。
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
  if (deleteSource && src != dst) {
    QFile::setPermissions(src, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    QFile::remove(src);
  }
  return true;
}

/// 收集模组内所有“含 png 的文件夹”（排除游戏数据目录），返回 <文件夹相对名, 图片列表>。
/// 每个文件夹整体移入 cache/content/<文件夹相对名>/，保留原文件名。
struct ContentGroup {
  QString relName;
  QStringList photos;  // 原始绝对路径（移动前）
};

QList<ContentGroup> findContentGroups(const QString& modDir)
{
  QList<ContentGroup> groups;
  QDirIterator it(modDir, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
  while (it.hasNext()) {
    const QString dir = it.next();
    const QString rel = QDir(modDir).relativeFilePath(dir);
    // 顶层 mod_icon.png / thumbnail.png 所在根不算内容文件夹。
    if (rel == QStringLiteral(".")) {
      continue;
    }
    // 路径任一段是游戏数据目录则跳过（含其所有子目录）。
    bool skip = false;
    for (const QString& seg : rel.split(QLatin1Char('/'))) {
      if (dataDirNames().contains(seg.toLower())) {
        skip = true;
        break;
      }
    }
    if (skip) {
      continue;
    }
    const QFileInfoList imgs = QDir(dir).entryInfoList(
        QStringList{QStringLiteral("*.png")}, QDir::Files, QDir::Name);
    if (imgs.isEmpty()) {
      continue;
    }
    ContentGroup g;
    g.relName = rel;
    for (const QFileInfo& fi : imgs) {
      g.photos.append(fi.absoluteFilePath());
    }
    groups.append(g);
  }
  return groups;
}

/// 把模组的介绍/图标/内容图移进 cache。thumbnail.png 只复制、保持原名（MO2 用）。
/// 返回 cache 目录；同时输出内容图在 cache 中的绝对路径（供卡片轮播/打开）。
QString harvestMod(const QString& modDir, const QString& cacheRoot, QStringList* contentOut)
{
  const QString cacheDir =
      cacheRoot + QLatin1Char('/') + sanitizeKey(QFileInfo(modDir).fileName());
  QDir().mkpath(cacheDir);

  // 1) mod_config.ini（介绍）：移入 cache，保留原名。
  takeOver(modDir + QStringLiteral("/mod_config.ini"),
           cacheDir + QStringLiteral("/mod_config.ini"), true);

  // 2) mod_icon.png（模组图标）：移入 cache，保留原名——不改名、不重建。
  takeOver(modDir + QStringLiteral("/mod_icon.png"),
           cacheDir + QStringLiteral("/mod_icon.png"), true);

  // 3) thumbnail.png：MO2 列表封面，只复制、保持原名，绝不改名/删除。
  const QString thumbSrc = modDir + QStringLiteral("/thumbnail.png");
  if (QFileInfo::exists(thumbSrc)) {
    takeOver(thumbSrc, cacheDir + QStringLiteral("/thumbnail.png"), false);
  }

  // 4) 所有含图文件夹整体移入 cache/content/<相对名>/。
  const QList<ContentGroup> groups = findContentGroups(modDir);
  const QString contentRoot = cacheDir + QStringLiteral("/content");
  for (const ContentGroup& g : groups) {
    const QString dstDir = contentRoot + QLatin1Char('/') + g.relName;
    QDir().mkpath(dstDir);
    for (const QString& src : g.photos) {
      const QString dst = dstDir + QLatin1Char('/') + QFileInfo(src).fileName();
      if (takeOver(src, dst, true) && contentOut) {
        contentOut->append(dst);
      }
    }
  }
  return cacheDir;
}

/// 找卡片封面：优先 mod_icon.png，其次 thumbnail.png（都在 cache 里，保持原名）。
QString coverInCache(const QString& cacheDir)
{
  for (const QString& name :
       {QStringLiteral("mod_icon.png"), QStringLiteral("thumbnail.png")}) {
    const QString p = cacheDir + QLatin1Char('/') + name;
    if (QFileInfo::exists(p)) {
      return p;
    }
  }
  return QString();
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

/// 图片显示区：默认固定显示模组图标；滚轮临时预览内容图；点击打开查看器。
class PhotoLabel : public QLabel
{
 public:
  PhotoLabel(const QString& iconPath, const QStringList& content,
             const QString& modName, QWidget* parent = nullptr)
      : QLabel(parent), m_icon(iconPath), m_content(content), m_modName(modName)
  {
    setFixedSize(kCoverSide, kCoverSide);
    setAlignment(Qt::AlignCenter);
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
    setStyleSheet(QStringLiteral("background:#f2f5f9;border-radius:6px;"));
    showIcon();
  }

  /// 打开内容图查看器（滑块 + 淡入淡出 + 滚轮）。由卡片按钮调用。
  void openViewer();

 protected:
  void wheelEvent(QWheelEvent* ev) override
  {
    if (m_content.isEmpty()) {
      return;  // 无内容图：固定图标，不响应滚轮
    }
    const int dy = ev->angleDelta().y();
    if (dy == 0) {
      return;
    }
    // 滚轮向上 = 上一张，向下 = 下一张；idx<0 表示当前显示图标。
    int idx = m_previewIdx;
    if (dy > 0) {
      idx = (idx <= 0) ? m_content.size() - 1 : idx - 1;
    } else {
      idx = (idx + 1) % m_content.size();
    }
    m_previewIdx = idx;
    showAt(idx);
    QToolTip::showText(ev->globalPosition().toPoint(),
                       QStringLiteral("%1  %2/%3")
                           .arg(m_modName)
                           .arg(idx + 1)
                           .arg(m_content.size()),
                       this);
    ev->accept();
  }

  void mousePressEvent(QMouseEvent* ev) override
  {
    if (ev->button() == Qt::LeftButton) {
      openViewer();
    }
    QLabel::mousePressEvent(ev);
  }

  void leaveEvent(QEvent* ev) override
  {
    // 鼠标移开：恢复固定显示模组图标。
    m_previewIdx = -1;
    showIcon();
    QLabel::leaveEvent(ev);
  }

 private:
  void showIcon()
  {
    const QPixmap pix(m_icon);
    if (!pix.isNull()) {
      setPixmap(pix.scaled(kCoverSide, kCoverSide, Qt::KeepAspectRatio,
                           Qt::SmoothTransformation));
    } else {
      clear();
    }
  }
  void showAt(int idx)
  {
    if (idx < 0 || idx >= m_content.size()) {
      return;
    }
    const QPixmap pix(m_content.at(idx));
    if (!pix.isNull()) {
      setPixmap(pix.scaled(kCoverSide, kCoverSide, Qt::KeepAspectRatio,
                           Qt::SmoothTransformation));
    }
  }

  QString m_icon;
  QStringList m_content;
  QString m_modName;
  int m_previewIdx = -1;
};

/// 内容图查看器：大图 + 多图淡入淡出幻灯片 + 滚轮切上下图 + 双击用系统默认程序打开原图。
class ContentViewer : public QWidget
{
 public:
  ContentViewer(const QString& modName, const QStringList& photos, QWidget* parent = nullptr)
      : QWidget(parent, Qt::Window), m_photos(photos)
  {
    setWindowTitle(modName + QStringLiteral(" — 内容图"));
    resize(880, 660);
    setAttribute(Qt::WA_DeleteOnClose, true);

    auto* v = new QVBoxLayout(this);
    m_image = new QLabel();
    m_image->setAlignment(Qt::AlignCenter);
    m_image->setMinimumSize(640, 480);
    m_image->setStyleSheet(QStringLiteral("background:#1e1e1e;"));
    m_image->setMouseTracking(true);
    m_image->installEventFilter(this);
    // 淡入淡出作用于 QGraphicsOpacityEffect（QLabel 的 windowOpacity 对子控件无效）。
    m_effect = new QGraphicsOpacityEffect(m_image);
    m_effect->setOpacity(1.0);
    m_image->setGraphicsEffect(m_effect);
    v->addWidget(m_image, 1);

    auto* bar = new QHBoxLayout();
    m_counter = new QLabel();
    m_counter->setAlignment(Qt::AlignCenter);
    bar->addWidget(m_counter);

    auto* openBtn = new QPushButton(QStringLiteral("用系统查看器打开原图"));
    connect(openBtn, &QPushButton::clicked, this, &ContentViewer::openOriginal);
    bar->addWidget(openBtn);
    v->addLayout(bar);

    if (m_photos.size() > 1) {
      m_timer = new QTimer(this);
      m_timer->setInterval(3000);
      connect(m_timer, &QTimer::timeout, this, &ContentViewer::nextFade);
      m_timer->start();
    }
    showAt(0);
  }

  bool eventFilter(QObject* obj, QEvent* ev) override
  {
    if (obj == m_image && ev->type() == QEvent::Wheel) {
      auto* we = static_cast<QWheelEvent*>(ev);
      const int dy = we->angleDelta().y();
      if (dy != 0) {
        if (m_timer) m_timer->stop();  // 手动介入：暂停自动轮播
        const int n = m_photos.size();
        m_idx = (m_idx + (dy > 0 ? -1 : 1) + n) % n;
        showAt(m_idx);
        we->accept();
        return true;
      }
    }
    if (obj == m_image && ev->type() == QEvent::MouseButtonDblClick) {
      openOriginal();
      return true;
    }
    return QWidget::eventFilter(obj, ev);
  }

 private:
  void showAt(int idx)
  {
    if (idx < 0 || idx >= m_photos.size()) {
      return;
    }
    const QPixmap pix(m_photos.at(idx));
    if (!pix.isNull()) {
      m_image->setPixmap(pix.scaled(m_image->size(), Qt::KeepAspectRatio,
                                    Qt::SmoothTransformation));
    }
    m_counter->setText(QStringLiteral("%1 / %2")
                           .arg(idx + 1)
                           .arg(m_photos.size()));
  }

  /// 多图淡入淡出：淡出→换图→淡入，作用于 QGraphicsOpacityEffect::opacity。
  void nextFade()
  {
    if (m_photos.size() < 2 || m_animating) {
      return;
    }
    m_animating = true;
    auto* fadeOut = new QPropertyAnimation(m_effect, "opacity", this);
    fadeOut->setDuration(400);
    fadeOut->setStartValue(1.0);
    fadeOut->setEndValue(0.0);
    connect(fadeOut, &QPropertyAnimation::finished, this, [this, fadeOut]() {
      m_idx = (m_idx + 1) % m_photos.size();
      showAt(m_idx);
      fadeOut->deleteLater();
      auto* fadeIn = new QPropertyAnimation(m_effect, "opacity", this);
      fadeIn->setDuration(400);
      fadeIn->setStartValue(0.0);
      fadeIn->setEndValue(1.0);
      connect(fadeIn, &QPropertyAnimation::finished, this, [this, fadeIn]() {
        fadeIn->deleteLater();
        m_animating = false;
      });
      fadeIn->start();
    });
    fadeOut->start();
  }

  void openOriginal()
  {
    if (m_idx >= 0 && m_idx < m_photos.size()) {
      QDesktopServices::openUrl(QUrl::fromLocalFile(m_photos.at(m_idx)));
    }
  }

  QStringList m_photos;
  int m_idx = 0;
  bool m_animating = false;
  QLabel* m_image = nullptr;
  QLabel* m_counter = nullptr;
  QTimer* m_timer = nullptr;
  QGraphicsOpacityEffect* m_effect = nullptr;
};

void PhotoLabel::openViewer()
{
  if (m_content.isEmpty()) {
    return;
  }
  auto* viewer = new ContentViewer(m_modName, m_content, this);
  viewer->show();
}

/// 单张卡片：左侧固定图标（可滚轮预览/点击打开），右侧介绍（读 cache 的 mod_config.ini）。
QWidget* buildCard(const QString& folderName, const QString& iconPath,
                   const QStringList& content, const nsc::ModInfo& info)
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

  if (!iconPath.isEmpty() || !content.isEmpty()) {
    auto* img = new PhotoLabel(iconPath, content, folderName, card);
    img->setToolTip(content.isEmpty()
                        ? folderName
                        : folderName + QStringLiteral("（滚轮预览内容图，点击打开）"));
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

  // 重命名模组后同步 cache 目录名：缓存从 plugins/nsc_gallery_cache/<旧名>
  // 迁到 <新名>，展示仍读 cache，PNG 原名不变。
  nsc::syncGalleryCacheNames(mdir, enabled);

  int shown = 0;

  for (const QString& name : enabled) {
    const QString modDir = mdir + QLatin1Char('/') + name;
    if (!QFileInfo(modDir).isDir()) {
      continue;
    }

    // 把介绍/图标/所有内容图移进 cache；显示统一读 cache。
    QStringList content;
    const QString cacheDir = harvestMod(modDir, cache, &content);
    const QString icon = coverInCache(cacheDir);

    nsc::ModInfo info;
    const QString cachedIni = cacheDir + QStringLiteral("/mod_config.ini");
    if (QFileInfo::exists(cachedIni)) {
      nsc::readModInfo(cacheDir, info);
    }

    if (!info.valid() && icon.isEmpty() && content.isEmpty()) {
      continue;  // 不是带介绍/图片的模组
    }
    m_row->addWidget(buildCard(name, icon, content, info));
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
