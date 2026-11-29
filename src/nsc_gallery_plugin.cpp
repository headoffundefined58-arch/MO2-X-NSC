#include "nsc_gallery_plugin.h"

#include <QCoreApplication>
#include <QDockWidget>
#include <QFileInfo>
#include <QMainWindow>

#include "nsc_gallery.h"

NscGalleryPlugin::NscGalleryPlugin([[maybe_unused]] QObject* parent)
    : MOBase::IPluginTool(), m_Organizer(nullptr), m_parentWidget(nullptr)
{
}

bool NscGalleryPlugin::init(MOBase::IOrganizer* organizer)
{
  m_Organizer = organizer;
  if (!m_Organizer) {
    return false;
  }
  // UI 就绪后 MO2 会把主窗口交给我们：在这里把面板挂进右侧 dock 区，
  // 效果等同「画廊做进右边的内容」，而不是弹窗。
  m_Organizer->onUserInterfaceInitialized(
      [this](QMainWindow* window) { attachToMainWindow(window); });
  return true;
}

void NscGalleryPlugin::attachToMainWindow(QMainWindow* window)
{
  if (!window || m_dock) {
    return;
  }
  m_dock = new QDockWidget(QStringLiteral("NSC 模组画廊"), window);
  m_dock->setObjectName(QStringLiteral("nscGalleryDock"));
  m_dock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
  m_dock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable |
                      QDockWidget::DockWidgetClosable);

  m_panel = new NscGalleryPanel(m_Organizer, m_dock);
  m_dock->setWidget(m_panel);
  m_dock->setMinimumWidth(320);

  window->addDockWidget(Qt::RightDockWidgetArea, m_dock);
  m_dock->show();
}

void NscGalleryPlugin::ensurePanel()
{
  if (!m_Organizer) {
    return;
  }
  if (!m_dock) {
    // onUserInterfaceInitialized 尚未触发（极少数启动时序）时，退化为用父窗口兜底。
    if (auto* mw = qobject_cast<QMainWindow*>(m_parentWidget)) {
      attachToMainWindow(mw);
    } else if (m_parentWidget) {
      attachToMainWindow(qobject_cast<QMainWindow*>(m_parentWidget->window()));
    }
  }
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
      "Embeds an NSC mod gallery panel in the right side of the MO2 main window: "
      "cover art (mod_icon.png / thumbnail.png) plus author, version and "
      "description from mod_config.ini / meta.ini for every enabled mod.");
}

MOBase::VersionInfo NscGalleryPlugin::version() const
{
  return MOBase::VersionInfo(QStringLiteral("1.1.0"));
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
  return QStringLiteral("显示/隐藏右侧的 NSC 模组画廊面板");
}

QIcon NscGalleryPlugin::icon() const
{
  const QString iconPath =
      QCoreApplication::applicationDirPath() + QStringLiteral("/plugins/nsc_icon.png");
  if (QFileInfo::exists(iconPath)) {
    return QIcon(iconPath);
  }
  return QIcon();
}

void NscGalleryPlugin::display() const
{
  auto* self = const_cast<NscGalleryPlugin*>(this);
  self->ensurePanel();
  if (m_dock) {
    m_dock->show();
    m_dock->raise();
    if (m_panel) {
      m_panel->refresh();
    }
  }
}
