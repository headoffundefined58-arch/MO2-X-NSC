#include "nsc_roster_plugin.h"

#include <QApplication>
#include <QStyle>

#include "nsc_roster_editor.h"

NscRosterPlugin::NscRosterPlugin([[maybe_unused]] QObject* parent)
    : MOBase::IPluginTool()
{
  Q_UNUSED(parent);
}

bool NscRosterPlugin::init(MOBase::IOrganizer* organizer)
{
  m_organizer = organizer;
  if (!m_organizer) return false;
  // 只服务 NSC / NS4 两款游戏；入口仅挂在 MO2「工具」菜单，不注册任何快捷键。
  return true;
}

QString NscRosterPlugin::gameShort() const
{
  if (!m_organizer) return QString();
  const MOBase::IPluginGame* game = m_organizer->managedGame();
  if (!game) return QString();
  const QString name = game->gameName().toUpper();
  if (name.contains(QStringLiteral("STORM 4")) ||
      name.contains(QStringLiteral("STORM4")) ||
      game->gameShortName().compare(QStringLiteral("NS4"), Qt::CaseInsensitive) == 0)
    return QStringLiteral("NS4");
  if (name.contains(QStringLiteral("STORM CONNECTIONS")) ||
      name.contains(QStringLiteral("NARUTO X BORUTO")) ||
      game->gameShortName().compare(QStringLiteral("NSC"), Qt::CaseInsensitive) == 0)
    return QStringLiteral("NSC");
  return QString();
}

void NscRosterPlugin::toggleEditor() const
{
  if (!m_organizer) return;
  if (m_editor && m_editor->isVisible()) {
    m_editor->close();
    return;
  }
  const QString g = gameShort();
  if (g != QStringLiteral("NSC") && g != QStringLiteral("NS4")) return;

  if (!m_editor) {
    m_editor = new nsc::NscRosterEditor(m_organizer->basePath(),
                                        m_organizer->profileName(), g,
                                        m_parentWidget);
  }
  m_editor->show();
  m_editor->raise();
  m_editor->activateWindow();
}

// --- IPluginTool：出现在 MO2「工具」下拉菜单 ---
QString NscRosterPlugin::displayName() const
{
  return QStringLiteral("NSC 角色名单编辑器");
}

QString NscRosterPlugin::tooltip() const
{
  return QStringLiteral("拖拽 ADD 忍者到选人页/槽位（仅 NSC / NS4）");
}

QIcon NscRosterPlugin::icon() const
{
  if (QApplication::instance()) {
    return QApplication::style()->standardIcon(QStyle::SP_ComputerIcon);
  }
  return QIcon();
}

void NscRosterPlugin::display() const
{
  toggleEditor();
}

void NscRosterPlugin::setParentWidget(QWidget* widget)
{
  m_parentWidget = widget;
}

QString NscRosterPlugin::name() const
{
  return QStringLiteral("NscRoster");
}

QString NscRosterPlugin::author() const
{
  return QStringLiteral("Icarus");
}

QString NscRosterPlugin::description() const
{
  return QStringLiteral("MO2 工具菜单中的角色名单编辑器，仅用于 NSC / NS4。");
}

MOBase::VersionInfo NscRosterPlugin::version() const
{
  return MOBase::VersionInfo(QStringLiteral("1.1.0"));
}

QList<MOBase::PluginSetting> NscRosterPlugin::settings() const
{
  return {};
}

std::vector<std::shared_ptr<const MOBase::IPluginRequirement>>
NscRosterPlugin::requirements() const
{
  // 用 gameShort() 的同一套判断，保证只在 NSC / NS4 实例里出现工具菜单项。
  auto checker = [](MOBase::IOrganizer* o) -> bool {
    if (!o) return false;
    const MOBase::IPluginGame* game = o->managedGame();
    if (!game) return false;
    const QString name = game->gameName().toUpper();
    const QString shortName = game->gameShortName().toUpper();
    if (name.contains(QStringLiteral("STORM 4")) ||
        name.contains(QStringLiteral("STORM4")) ||
        shortName == QStringLiteral("NS4"))
      return true;
    if (name.contains(QStringLiteral("STORM CONNECTIONS")) ||
        name.contains(QStringLiteral("NARUTO X BORUTO")) ||
        shortName == QStringLiteral("NSC"))
      return true;
    return false;
  };
  std::vector<std::shared_ptr<const MOBase::IPluginRequirement>> out;
  out.push_back(MOBase::PluginRequirementFactory::basic(
      checker, QStringLiteral("NSC / NS4 only")));
  return out;
}
