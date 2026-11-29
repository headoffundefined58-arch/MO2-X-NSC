#include "nsc_gallery.h"

#include <QFile>
#include <QGroupBox>
#include <QLabel>
#include <QGridLayout>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QTextStream>
#include <QVBoxLayout>
#include <QFileInfo>
#include <QDir>
#include <QPixmap>

#include "nsc_meta.h"

namespace {

struct CardData {
  QString modName;
  QString png;
  nsc::ModInfo info;
};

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
      out.append(line.mid(1).trimmed());
    }
  }
  return out;
}

QString findPng(const QString& modDir)
{
  for (const QString& name : {QStringLiteral("mod_icon.png"), QStringLiteral("thumbnail.png")}) {
    const QString p = modDir + QLatin1Char('/') + name;
    if (QFileInfo::exists(p)) {
      return p;
    }
  }
  // 浅层头文件夹
  const QFileInfoList subs = QDir(modDir).entryInfoList(
      QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
  for (const QFileInfo& s : subs) {
    for (const QString& name : {QStringLiteral("mod_icon.png"), QStringLiteral("thumbnail.png")}) {
      const QString p = s.absoluteFilePath() + QLatin1Char('/') + name;
      if (QFileInfo::exists(p)) {
        return p;
      }
    }
  }
  return QString();
}

}  // namespace

NscGalleryDialog::NscGalleryDialog(const QString& modsDir, const QString& modlistPath,
                                   QWidget* parent)
    : QDialog(parent), m_modsDir(modsDir), m_modlistPath(modlistPath)
{
  setWindowTitle(QStringLiteral("NSC 模组画廊 — 启用模组的封面与作者信息"));
  resize(1000, 750);

  auto* outer = new QVBoxLayout(this);
  auto* header = new QLabel(
      QStringLiteral("当前启用的模组（按加载顺序）。封面来自 mod_icon.png / thumbnail.png，"
                     "文字来自 mod_config.ini / meta.ini。"));
  header->setWordWrap(true);
  outer->addWidget(header);

  auto* scroll = new QScrollArea();
  scroll->setWidgetResizable(true);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  // refresh() 会把内容 widget 塞进 scroll
  scroll->setObjectName(QStringLiteral("galleryScroll"));
  outer->addWidget(scroll, 1);

  auto* btn = new QPushButton(QStringLiteral("刷新"));
  connect(btn, &QPushButton::clicked, this, &NscGalleryDialog::refresh);
  outer->addWidget(btn);

  refresh();
}

void NscGalleryDialog::refresh()
{
  QScrollArea* scroll = findChild<QScrollArea*>(QStringLiteral("galleryScroll"));
  if (!scroll) {
    return;
  }

  QWidget* container = new QWidget();
  auto* grid = new QGridLayout(container);

  int col = 0;
  int row = 0;
  for (const QString& name : enabledMods(m_modlistPath)) {
    const QString modDir = m_modsDir + QLatin1Char('/') + name;
    if (!QFileInfo(modDir).isDir()) {
      continue;
    }
    nsc::ModInfo info;
    nsc::readModInfo(modDir, info);
    const QString png = findPng(modDir);
    if (!info.valid() && png.isEmpty()) {
      continue;  // 不是 NSC 模组，跳过
    }

    auto* card = new QGroupBox(info.name.isEmpty() ? name : info.name);
    card->setFixedWidth(310);
    auto* lay = new QVBoxLayout(card);

    if (!png.isEmpty()) {
      QPixmap pix(png);
      if (!pix.isNull()) {
        auto* img = new QLabel();
        img->setPixmap(pix.scaledToHeight(200, Qt::SmoothTransformation));
        img->setAlignment(Qt::AlignCenter);
        img->setStyleSheet(QStringLiteral("border:1px solid #888; background:#f0f0f0;"));
        lay->addWidget(img);
      }
    }

    QStringList parts;
    if (!info.author.isEmpty()) {
      parts << QStringLiteral("作者: ") + info.author;
    }
    if (!info.version.isEmpty()) {
      parts << QStringLiteral("版本: ") + info.version;
    }
    if (!info.lastUpdate.isEmpty()) {
      parts << QStringLiteral("更新: ") + info.lastUpdate;
    }
    auto* metaLabel = new QLabel(parts.isEmpty() ? QStringLiteral("（无作者信息）")
                                                 : parts.join(QStringLiteral("  |  ")));
    metaLabel->setWordWrap(true);
    metaLabel->setStyleSheet(QStringLiteral("font-weight:bold; color:#2a5d8f;"));
    lay->addWidget(metaLabel);

    const QString desc = info.description.isEmpty()
                             ? QStringLiteral("（无介绍）")
                             : info.description;
    auto* descLabel = new QLabel(desc);
    descLabel->setWordWrap(true);
    descLabel->setAlignment(Qt::AlignTop);
    descLabel->setStyleSheet(QStringLiteral("color:#333;"));
    lay->addWidget(descLabel, 1);

    grid->addWidget(card, row, col);
    ++col;
    if (col >= 3) {
      col = 0;
      ++row;
    }
  }

  if (grid->count() == 0) {
    auto* empty = new QLabel(
        QStringLiteral("没有找到带 mod_config.ini / mod_icon.png 的启用模组。\n"
                       "请确认模组已启用（列表里是 +）且目录内有 NSC 元数据。"));
    empty->setAlignment(Qt::AlignCenter);
    grid->addWidget(empty, 0, 0);
  }

  scroll->setWidget(container);
}
