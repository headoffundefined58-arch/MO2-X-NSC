#include "nsc_gallery_plugin.h"

#include <QCoreApplication>
#include <QFileInfo>

#include "nsc_gallery.h"

NscGalleryPlugin::NscGalleryPlugin([[maybe_unused]] QObject* parent)
    : MOBase::IPluginTool(), m_Organizer(nullptr), m_parentWidget(nullptr)
{
}

bool NscGalleryPlugin::init(MOBase::IOrganizer* organizer)
{
  m_Organizer = organizer;
  return m_Organizer != nullptr;
}

QString NscGalleryPlugin::name() const
{
  return QStringLiteral("NscGallery");
}

QString NscGalleryPlugin::author() const
{
  return QStringLiteral("Icarus");
}

QString NscGalleryPlugin::description() const
{
  return QStringLiteral(
      "MO2 toolbar gallery: shows cover art and author info (mod_config.ini) "
      "for enabled NSC mods. Only active for NSC/NS4 game instances.");
}

MOBase::VersionInfo NscGalleryPlugin::version() const
{
  return MOBase::VersionInfo(QStringLiteral("1.0.0"));
}

QList<MOBase::PluginSetting> NscGalleryPlugin::settings() const
{
  return {};
}

QString NscGalleryPlugin::displayName() const
{
  return QStringLiteral("NSC 模组画廊");
}

QString NscGalleryPlugin::tooltip() const
{
  return QStringLiteral("查看启用 NSC 模组的封面、作者、版本与介绍");
}

QIcon NscGalleryPlugin::icon() const
{
  const QString iconPath = QCoreApplication::applicationDirPath() +
                           QStringLiteral("/plugins/nsc_icon.png");
  if (QFileInfo::exists(iconPath)) {
    return QIcon(iconPath);
  }
  return QIcon();
}

void NscGalleryPlugin::display() const
{
  if (!m_Organizer) {
    return;
  }
  const QString modsDir = m_Organizer->basePath() + QStringLiteral("/mods");
  const QString modlist = m_Organizer->basePath() + QStringLiteral("/profiles/") +
                          m_Organizer->profileName() + QStringLiteral("/modlist.txt");
  NscGalleryDialog dlg(modsDir, modlist, m_parentWidget);
  dlg.exec();
}
