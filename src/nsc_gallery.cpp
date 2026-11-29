#include "nsc_gallery.h"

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

/// 单张卡片：封面 + 名称 + 作者/版本/更新 + 介绍。
QWidget* buildCard(const QString& folderName, const QString& modDir)
{
  nsc::ModInfo info;
  nsc::readModInfo(modDir, info);
  const QString cover = findCover(modDir);

  auto* card = new QFrame();
  card->setObjectName(QStringLiteral("nscCard"));
  card->setStyleSheet(QStringLiteral(
      "#nscCard{background:#ffffff;border:1px solid #d6dde6;border-radius:8px;}"
      "#nscCard QLabel{background:transparent;}"));
  auto* lay = new QVBoxLayout(card);
  lay->setContentsMargins(10, 10, 10, 10);
  lay->setSpacing(6);

  if (!cover.isEmpty()) {
    QPixmap pix(cover);
    if (!pix.isNull()) {
      auto* img = new QLabel();
      img->setAlignment(Qt::AlignCenter);
      img->setPixmap(pix.scaledToWidth(330, Qt::SmoothTransformation));
      img->setStyleSheet(QStringLiteral("border-radius:6px;"));
      lay->addWidget(img);
    }
  }

  auto* name = new QLabel(info.name.isEmpty() ? folderName : info.name);
  name->setWordWrap(true);
  QFont f = name->font();
  f.setPointSizeF(f.pointSizeF() + 1.5);
  f.setBold(true);
  name->setFont(f);
  name->setStyleSheet(QStringLiteral("color:#1f3b57;"));
  lay->addWidget(name);

  if (!info.name.isEmpty() && info.name != folderName) {
    auto* folder = new QLabel(QStringLiteral("目录: ") + folderName);
    folder->setWordWrap(true);
    folder->setStyleSheet(QStringLiteral("color:#8a94a0;font-size:9pt;"));
    lay->addWidget(folder);
  }

  QStringList parts;
  if (!info.author.isEmpty()) {
    parts << QStringLiteral("作者 ") + info.author;
  }
  if (!info.version.isEmpty()) {
    parts << QStringLiteral("v") + info.version;
  }
  if (!info.lastUpdate.isEmpty()) {
    parts << info.lastUpdate;
  }
  if (!parts.isEmpty()) {
    auto* meta = new QLabel(parts.join(QStringLiteral("   ·   ")));
    meta->setWordWrap(true);
    meta->setStyleSheet(
        QStringLiteral("color:#2a6fa8;font-weight:bold;font-size:9.5pt;"));
    lay->addWidget(meta);
  }

  auto* desc = new QLabel(info.description.isEmpty() ? QStringLiteral("（该模组未附介绍）")
                                                    : info.description);
  desc->setWordWrap(true);
  desc->setAlignment(Qt::AlignTop | Qt::AlignLeft);
  desc->setTextInteractionFlags(Qt::TextSelectableByMouse);
  desc->setStyleSheet(QStringLiteral("color:#3b4450;font-size:9.5pt;"));
  lay->addWidget(desc);

  return card;
}

}  // namespace

NscGalleryPanel::NscGalleryPanel(MOBase::IOrganizer* organizer, QWidget* parent)
    : QWidget(parent), m_organizer(organizer)
{
  setObjectName(QStringLiteral("nscGalleryPanel"));
  auto* outer = new QVBoxLayout(this);
  outer->setContentsMargins(8, 8, 8, 8);
  outer->setSpacing(6);

  auto* head = new QHBoxLayout();
  auto* title = new QLabel(QStringLiteral("NSC 模组画廊"));
  QFont tf = title->font();
  tf.setBold(true);
  tf.setPointSizeF(tf.pointSizeF() + 1.0);
  title->setFont(tf);
  title->setStyleSheet(QStringLiteral("color:#1f3b57;"));
  head->addWidget(title);
  head->addStretch(1);

  auto* refreshBtn = new QPushButton(QStringLiteral("刷新"));
  refreshBtn->setFixedHeight(24);
  head->addWidget(refreshBtn);
  outer->addLayout(head);

  m_summary = new QLabel();
  m_summary->setWordWrap(true);
  m_summary->setStyleSheet(QStringLiteral("color:#7b8794;font-size:9pt;"));
  outer->addWidget(m_summary);

  m_scroll = new QScrollArea();
  m_scroll->setWidgetResizable(true);
  m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  m_scroll->setFrameShape(QFrame::NoFrame);
  outer->addWidget(m_scroll, 1);

  m_list = new QVBoxLayout();
  m_list->setContentsMargins(2, 2, 2, 2);
  m_list->setSpacing(10);
  m_list->addStretch(1);

  // 容器只建一次：refresh() 只重建卡片，避免布局随旧 widget 一起被销毁。
  auto* container = new QWidget();
  container->setStyleSheet(QStringLiteral("background:transparent;"));
  container->setLayout(m_list);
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
  if (!m_list || !m_scroll) {
    return;
  }
  const QString mlPath = modlistPath();
  const QFileInfo ml(mlPath);
  m_lastStamp = ml.exists()
                    ? QString::number(ml.lastModified().toMSecsSinceEpoch())
                    : QStringLiteral("<missing>");

  // 清空旧卡片
  while (QLayoutItem* item = m_list->takeAt(0)) {
    if (QWidget* w = item->widget()) {
      w->deleteLater();
    }
    delete item;
  }

  const QString mdir = modsDir();
  const QStringList enabled = enabledMods(mlPath);
  int shown = 0;
  int skipped = 0;

  for (const QString& name : enabled) {
    const QString modDir = mdir + QLatin1Char('/') + name;
    if (!QFileInfo(modDir).isDir()) {
      ++skipped;
      continue;
    }
    nsc::ModInfo info;
    nsc::readModInfo(modDir, info);
    const QString cover = findCover(modDir);
    if (!info.valid() && cover.isEmpty()) {
      ++skipped;  // 不是带元数据的 NSC 模组（普通贴图包等）
      continue;
    }
    m_list->addWidget(buildCard(name, modDir));
    ++shown;
  }

  m_list->addStretch(1);
  m_cards = shown;

  if (m_summary) {
    m_summary->setText(
        QStringLiteral("已启用 %1 个模组，其中 %2 个带封面/作者信息%3")
            .arg(enabled.size())
            .arg(shown)
            .arg(skipped > 0 ? QStringLiteral("（%1 个无元数据，已略过）").arg(skipped)
                             : QString()));
  }
}
