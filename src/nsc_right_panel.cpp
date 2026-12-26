#include "nsc_right_panel.h"

#include <QAbstractItemView>
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QListWidgetItem>
#include <QPixmap>
#include <QPushButton>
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

QString elideText(const QString& text, int maxChars, const QFont& font)
{
  QString t = text;
  t.replace(QLatin1Char('\r'), QLatin1Char(' '));
  t.replace(QLatin1Char('\n'), QLatin1Char(' '));
  t = t.simplified();
  const QFontMetrics fm(font);
  return fm.elidedText(t, Qt::ElideRight, maxChars * 12);
}

}  // namespace

NscRightPanel::NscRightPanel(MOBase::IOrganizer* organizer, QWidget* parent)
    : QWidget(parent), m_organizer(organizer)
{
  setObjectName(QStringLiteral("nscRightPanel"));
  auto* outer = new QVBoxLayout(this);
  outer->setContentsMargins(6, 4, 6, 4);
  outer->setSpacing(4);

  auto* head = new QHBoxLayout();
  head->setContentsMargins(0, 0, 0, 0);
  head->setSpacing(6);
  auto* title = new QLabel(QStringLiteral("NSC 模组画廊"));
  title->setFont(cjkFont(title->font()));
  QFont tf = title->font();
  tf.setBold(true);
  title->setFont(tf);
  title->setStyleSheet(QStringLiteral("color:#1f3b57;"));
  head->addWidget(title);

  m_summary = new QLabel();
  m_summary->setFont(cjkFont(m_summary->font()));
  m_summary->setStyleSheet(QStringLiteral("color:#7b8794;font-size:8pt;"));
  head->addWidget(m_summary);
  head->addStretch(1);

  auto* refreshBtn = new QPushButton(QStringLiteral("刷新"));
  refreshBtn->setFixedHeight(22);
  refreshBtn->setCursor(Qt::PointingHandCursor);
  head->addWidget(refreshBtn);
  outer->addLayout(head);

  auto* splitter = new QSplitter(Qt::Horizontal, this);
  splitter->setChildrenCollapsible(false);
  outer->addWidget(splitter, 1);

  // ---- 左：已启用模组列表 + 介绍 / 封面 ----
  auto* left = new QWidget(splitter);
  auto* leftLay = new QVBoxLayout(left);
  leftLay->setContentsMargins(0, 0, 0, 0);
  leftLay->setSpacing(4);

  m_list = new QListWidget(left);
  m_list->setAlternatingRowColors(true);
  m_list->setSelectionMode(QAbstractItemView::SingleSelection);
  m_list->setFont(cjkFont(m_list->font()));
  leftLay->addWidget(m_list, 1);

  auto* infoBox = new QFrame(left);
  infoBox->setFrameShape(QFrame::StyledPanel);
  auto* infoLay = new QHBoxLayout(infoBox);
  infoLay->setContentsMargins(4, 4, 4, 4);
  infoLay->setSpacing(6);
  m_cover = new QLabel(infoBox);
  m_cover->setFixedSize(96, 96);
  m_cover->setAlignment(Qt::AlignCenter);
  m_cover->setStyleSheet(QStringLiteral("background:#f2f5f9;border-radius:4px;"));
  infoLay->addWidget(m_cover, 0, Qt::AlignTop);
  m_desc = new QLabel(infoBox);
  m_desc->setFont(cjkFont(m_desc->font()));
  m_desc->setWordWrap(true);
  m_desc->setAlignment(Qt::AlignTop | Qt::AlignLeft);
  m_desc->setStyleSheet(QStringLiteral("color:#4a5563;font-size:8pt;"));
  infoLay->addWidget(m_desc, 1);
  infoBox->setMaximumHeight(112);
  leftLay->addWidget(infoBox, 0);
  splitter->addWidget(left);

  // ---- 右：忍者头像网格（编辑器同款资产） ----
  auto* right = new QWidget(splitter);
  auto* rightLay = new QVBoxLayout(right);
  rightLay->setContentsMargins(0, 0, 0, 0);
  m_avatarScroll = new QScrollArea(right);
  m_avatarScroll->setWidgetResizable(true);
  m_avatarScroll->setFrameShape(QFrame::NoFrame);
  auto* gridHost = new QWidget(m_avatarScroll);
  m_grid = new QGridLayout(gridHost);
  m_grid->setContentsMargins(2, 2, 2, 2);
  m_grid->setHorizontalSpacing(3);
  m_grid->setVerticalSpacing(3);
  m_grid->setAlignment(Qt::AlignTop | Qt::AlignLeft);
  m_avatarScroll->setWidget(gridHost);
  rightLay->addWidget(m_avatarScroll, 1);
  splitter->addWidget(right);
  splitter->setStretchFactor(0, 0);
  splitter->setStretchFactor(1, 1);
  splitter->setSizes({280, 420});

  connect(refreshBtn, &QPushButton::clicked, this, &NscRightPanel::refresh);
  connect(m_list, &QListWidget::currentItemChanged, this,
          &NscRightPanel::onModSelected);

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
    cell->setStyleSheet(QStringLiteral(
        "#nscAvatarCell{background:transparent;border:1px solid #c8d2dc;"
        "border-radius:5px;}"));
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

  // 头像资源代码形如 <4位characode><2位 costumeslot>（如 2pea02）。
  // 按精确 6 位代码优先、4 位基码兜底的顺序匹配，避免一个模组误亮整个角色全部形态。
  struct Candidate {
    QString exact;   // 可能是 6 位完整代码
    QString prefix;  // 4 位 characode 基码
  };
  QVector<Candidate> candidates;

  // 1) Characters/<code>/ —— ADD 角色目录，code 为 4 位 characode。
  const QDir chars(modDir + QStringLiteral("/Characters"));
  if (chars.exists()) {
    for (const QString& d : chars.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
      candidates.append({QString(), d});
    }
  }
  // 2) Models/<code>_<nn>/ —— 时装形态目录，可拼出精确 6 位头像代码。
  const QDir models(modDir + QStringLiteral("/Models"));
  if (models.exists()) {
    for (const QString& d : models.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
      const int us = d.indexOf(QLatin1Char('_'));
      if (us > 0) {
        const QString base = d.left(us);
        const QString slot = d.mid(us + 1);
        candidates.append({base + slot, base});
      } else {
        candidates.append({QString(), d});
      }
    }
  }
  // 3) 选人 / 头像图标文件名（只扫 ui/，避免遍历整包散文件）。
  for (const QString& sub :
       {QStringLiteral("/ui"), QStringLiteral("/Resources/Files/data/ui")}) {
    QDirIterator it(modDir + sub, QDir::Files | QDir::Hidden,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
      const QString fn = QFileInfo(it.next()).fileName();
      if (fn.startsWith(QStringLiteral("charsel"), Qt::CaseInsensitive) &&
          fn.endsWith(QStringLiteral(".xfbin"), Qt::CaseInsensitive)) {
        const QString base = fn.left(fn.size() - 13);  // 去掉 "charsel.xfbin"
        if (base.size() == 6) candidates.append({base, base.left(4)});
        else if (base.size() >= 4) candidates.append({QString(), base.left(4)});
      }
    }
  }

  QSet<QString> out;
  for (const Candidate& c : candidates) {
    const QString exact = c.exact.toLower();
    const QString prefix = c.prefix.toLower();
    if (!exact.isEmpty() && m_allCodes.contains(exact)) {
      out.insert(exact);
      continue;
    }
    if (prefix.isEmpty()) continue;
    // 只在没有更精确匹配时，才用 4 位基码匹配该角色的全部形态。
    bool any = false;
    for (const QString& code : m_allCodes) {
      if (code.startsWith(prefix, Qt::CaseInsensitive)) {
        out.insert(code);
        any = true;
      }
    }
    // 4 位基码无对应头像时（ADD 新角色），不做模糊猜测。
    Q_UNUSED(any);
  }
  m_modCodes.insert(modDir, out);
  return out;
}

void NscRightPanel::highlight(const QSet<QString>& codes)
{
  for (auto it = m_avatarCells.constBegin(); it != m_avatarCells.constEnd(); ++it) {
    const bool on = codes.contains(it.key());
    it.value()->setStyleSheet(
        on ? QStringLiteral(
               "#nscAvatarCell{background:#d8f3ff;border:2px solid #00a8e8;"
               "border-radius:5px;}")
           : QStringLiteral(
               "#nscAvatarCell{background:transparent;border:1px solid #c8d2dc;"
               "border-radius:5px;}"));
  }
  bool first = true;
  for (const QString& code : codes) {
    if (auto it = m_avatarCells.constFind(code); it != m_avatarCells.constEnd()) {
      if (first) {
        m_avatarScroll->ensureWidgetVisible(it.value());
        first = false;
      }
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

void NscRightPanel::showModInfo(const QString& modName)
{
  m_cover->clear();
  m_desc->clear();
  if (modName.isEmpty()) return;
  const QString modDir = modsDir() + QLatin1Char('/') + modName;
  const QString cacheDir = cacheRoot() + QLatin1Char('/') + sanitizeKey(modName);
  QDir().mkpath(cacheDir);
  nsc::harvestGalleryAssets(modDir);

  const QString cover = coverInCache(cacheDir);
  if (!cover.isEmpty()) {
    const QPixmap pix(cover);
    if (!pix.isNull()) {
      m_cover->setPixmap(pix.scaled(92, 92, Qt::KeepAspectRatio,
                                    Qt::SmoothTransformation));
    }
  }
  nsc::ModInfo info;
  nsc::readModInfo(cacheDir, info);
  QString text = info.name.isEmpty() ? modName : info.name;
  if (!info.author.isEmpty()) text += QStringLiteral("\n作者: ") + info.author;
  if (!info.version.isEmpty()) text += QStringLiteral("  v") + info.version;
  if (!info.description.isEmpty()) {
    text += QStringLiteral("\n") + info.description;
  }
  m_desc->setText(elideText(text, 160, m_desc->font()));
  m_desc->setToolTip(text);
}

void NscRightPanel::onModSelected(QListWidgetItem* current,
                                  [[maybe_unused]] QListWidgetItem* previous)
{
  if (!current) {
    highlight({});
    return;
  }
  const QString modName = current->data(Qt::UserRole).toString();
  showModInfo(modName);
  const QString modDir = modsDir() + QLatin1Char('/') + modName;
  const QSet<QString> codes = codesForMod(modDir);
  highlight(codes);
  if (m_summary) {
    m_summary->setText(QStringLiteral("已选 %1 · 高亮 %2 个忍者代码")
                           .arg(modName, QString::number(codes.size())));
  }
}

void NscRightPanel::tick()
{
  const QFileInfo fi(modlistPath());
  const QString stamp =
      fi.exists() ? QString::number(fi.lastModified().toMSecsSinceEpoch())
                  : QStringLiteral("<missing>");
  if (stamp != m_lastStamp) {
    refresh();
  }
}

void NscRightPanel::refresh()
{
  const QString ml = modlistPath();
  const QFileInfo fi(ml);
  m_lastStamp = fi.exists()
                    ? QString::number(fi.lastModified().toMSecsSinceEpoch())
                    : QStringLiteral("<missing>");

  const QString mdir = modsDir();
  nsc::syncGalleryCacheFolders(mdir);

  const QString oldSelected =
      m_list->currentItem() ? m_list->currentItem()->data(Qt::UserRole).toString()
                            : QString();

  m_list->blockSignals(true);
  m_list->clear();
  const QStringList enabled = enabledMods(ml);
  for (const QString& name : enabled) {
    const QString modDir = mdir + QLatin1Char('/') + name;
    if (!QFileInfo(modDir).isDir()) continue;
    nsc::ModInfo info;
    nsc::readModInfo(modDir, info);
    const QString label = info.name.isEmpty() ? name : info.name;
    auto* item = new QListWidgetItem(elideText(label, 40, m_list->font()));
    item->setData(Qt::UserRole, name);
    item->setToolTip(name);
    m_list->addItem(item);
  }
  m_list->blockSignals(false);

  if (m_summary) {
    m_summary->setText(QStringLiteral("已启用 %1 个 · 头像 %2 个")
                           .arg(enabled.size())
                           .arg(m_allCodes.size()));
  }
  if (m_list->count() > 0) {
    int row = -1;
    if (!oldSelected.isEmpty()) {
      for (int i = 0; i < m_list->count(); ++i) {
        if (m_list->item(i)->data(Qt::UserRole).toString() == oldSelected) {
          row = i;
          break;
        }
      }
    }
    m_list->setCurrentRow(row >= 0 ? row : 0);
  } else {
    showModInfo(QString());
    highlight({});
  }
}
