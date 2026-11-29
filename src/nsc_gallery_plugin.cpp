#include "nsc_gallery_plugin.h"

#include <QAction>
#include <QDockWidget>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QTimer>
#include <QWidget>

#include "nsc_gallery.h"

NscGalleryPlugin::NscGalleryPlugin([[maybe_unused]] QObject* parent)
    : MOBase::IPlugin(), m_Organizer(nullptr)
{
}

bool NscGalleryPlugin::init(MOBase::IOrganizer* organizer)
{
  m_Organizer = organizer;
  if (!m_Organizer) {
    return false;
  }
  // UI 就绪后把横条挂到主窗口顶部（主工具栏下方）。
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
  m_dock->setAllowedAreas(Qt::TopDockWidgetArea);
  // 固定区域：不可浮动、不可拖动、不可关闭（显隐只走「视图」菜单）。
  m_dock->setFeatures(QDockWidget::NoDockWidgetFeatures);
  m_dock->setFloating(false);

  auto* emptyTitle = new QWidget(m_dock);
  emptyTitle->setFixedHeight(0);
  m_dock->setTitleBarWidget(emptyTitle);

  m_panel = new NscGalleryPanel(m_Organizer, m_dock);
  m_dock->setWidget(m_panel);
  m_dock->setMinimumHeight(152);
  m_dock->setMaximumHeight(186);

  window->addDockWidget(Qt::TopDockWidgetArea, m_dock);
  m_dock->show();

  hookViewMenu(window);
}

void NscGalleryPlugin::hookViewMenu(QMainWindow* window)
{
  if (!window || !m_dock || m_toggle) {
    return;
  }
  QMenuBar* mb = window->menuBar();
  if (!mb) {
    return;
  }
  QMenu* view = nullptr;
  for (QAction* a : mb->actions()) {
    QMenu* m = a->menu();
    if (!m) {
      continue;
    }
    const QString obj = m->objectName().toLower();
    const QString t = m->title().toLower();
    if (obj.contains(QStringLiteral("view")) ||
        t.contains(QStringLiteral("view")) ||
        t.contains(QStringLiteral("视图"))) {
      view = m;
      break;
    }
  }
  if (!view) {
    return;
  }
  m_toggle = m_dock->toggleViewAction();
  m_toggle->setText(QStringLiteral("NSC 模组画廊"));
  m_toggle->setChecked(true);
  view->addAction(m_toggle);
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
      "Adds a fixed gallery strip under the main toolbar of the MO2 main window: "
      "cover art (mod_icon.png / thumbnail.png) plus author, version and description "
      "from mod_config.ini for every enabled mod. The cover and mod_config.ini are "
      "harvested into plugins/nsc_gallery_cache and removed from the mod folder. "
      "Toggle the strip from the View menu.");
}

MOBase::VersionInfo NscGalleryPlugin::version() const
{
  return MOBase::VersionInfo(QStringLiteral("1.2.0"));
}

QList<MOBase::PluginSetting> NscGalleryPlugin::settings() const
{
  return {};
}
