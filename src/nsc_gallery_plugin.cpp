#include "nsc_gallery_plugin.h"

#include <QCheckBox>
#include <QShortcut>
#include <QKeySequence>
#include <QSignalBlocker>
#include <QDockWidget>
#include <QMainWindow>
#include <QStatusBar>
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
  // UI 就绪后把横条挂到主窗口最底部。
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
  m_dock->setAllowedAreas(Qt::BottomDockWidgetArea);
  // 固定区域：不可浮动、不可拖动、不可关闭。
  m_dock->setFeatures(QDockWidget::NoDockWidgetFeatures);
  m_dock->setFloating(false);

  auto* emptyTitle = new QWidget(m_dock);
  emptyTitle->setFixedHeight(0);
  m_dock->setTitleBarWidget(emptyTitle);

  m_panel = new NscGalleryPanel(m_Organizer, m_dock);
  m_dock->setWidget(m_panel);
  m_dock->setMinimumHeight(152);
  m_dock->setMaximumHeight(176);

  window->addDockWidget(Qt::BottomDockWidgetArea, m_dock);
  // 启动 MO2 不默认展开：由状态栏勾选框或 Shift+F2 按需开启。
  m_dock->hide();

  addStatusToggle(window);

  // Shift+F2 切换画廊显隐（WindowShortcut：输入框获得焦点时不抢键）。
  auto* toggleShortcut = new QShortcut(
      QKeySequence(Qt::ShiftModifier | Qt::Key_F2), window);
  toggleShortcut->setContext(Qt::WindowShortcut);
  QObject::connect(toggleShortcut, &QShortcut::activated, this, [this]() {
    if (!m_dock) return;
    const bool next = !m_dock->isVisible();
    if (m_toggle) {
      const QSignalBlocker blocker(m_toggle);
      m_toggle->setChecked(next);
    }
    m_dock->setVisible(next);
  });
}

void NscGalleryPlugin::addStatusToggle(QMainWindow* window)
{
  if (!window || !m_dock || m_toggle) {
    return;
  }
  QStatusBar* sb = window->statusBar();
  if (!sb) {
    return;
  }
  m_toggle = new QCheckBox(QStringLiteral("NSC 画廊"), sb);
  m_toggle->setChecked(false);  // 启动不展开，与 dock 初始隐藏一致
  m_toggle->setToolTip(QStringLiteral("显示/隐藏底部的 NSC 模组画廊（Shift+F2）"));
  sb->addPermanentWidget(m_toggle);
  QObject::connect(m_toggle, &QCheckBox::toggled, m_dock, &QDockWidget::setVisible);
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
      "Adds a fixed gallery strip at the bottom of the MO2 main window: "
      "cover art (mod_icon.png / thumbnail.png) plus author, version and description "
      "from mod_config.ini for every enabled mod. Assets are harvested into "
      "plugins/nsc_gallery_cache/<mod name>, whose folders stay in sync with the "
      "installed mods (empty folders included). Only mod image and intro are shown; "
      "no multi-image preview. Toggle the strip with the checkbox in the status bar.");
}

MOBase::VersionInfo NscGalleryPlugin::version() const
{
  return MOBase::VersionInfo(QStringLiteral("1.4.2"));
}

QList<MOBase::PluginSetting> NscGalleryPlugin::settings() const
{
  return {};
}
