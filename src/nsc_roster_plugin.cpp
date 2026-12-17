#include "nsc_roster_plugin.h"

#include <QApplication>
#include <QStyle>

#include <memory>
#include <optional>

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
    // 模组/配置档案路径一律从 MO2 设置读取，不硬编码 basePath+/mods。
    // 用户在 MO2「设置→路径」里改过模组目录时，这里自动跟着走。
    const QString modsPath = m_organizer->modsPath();
    const QString profilePath = m_organizer->profilePath();
    const QString modlistFile = profilePath.isEmpty()
        ? QString()
        : profilePath + QStringLiteral("/modlist.txt");
    m_editor = new nsc::NscRosterEditor(m_organizer->basePath(), modsPath,
                                        modlistFile, g, m_parentWidget);
  }
  m_editor->show();
  m_editor->raise();
  m_editor->activateWindow();
}

// --- IPluginTool：出现在 MO2「工具」下拉菜单 ---
QString NscRosterPlugin::displayName() const
{
  return QStringLiteral("Character Roster Editor");
}

QString NscRosterPlugin::tooltip() const
{
  return QStringLiteral("Character Roster Editor — 拖拽 ADD 忍者到选人页/槽位（仅 NSC / NS4）");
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

namespace {

/// 自包含的游戏判定 requirement：不依赖 uibase 的工厂函数（链接器符号）。
class NscGameRequirement : public MOBase::IPluginRequirement
{
public:
  std::optional<Problem> check(MOBase::IOrganizer* o) const override
  {
    const QString msg = QStringLiteral("仅支持 NSC / NS4");
    if (!o) return Problem(msg);
    const MOBase::IPluginGame* game = o->managedGame();
    if (!game) return Problem(msg);
    const QString name = game->gameName().toUpper();
    const QString shortName = game->gameShortName().toUpper();
    const bool isNs4 = name.contains(QStringLiteral("STORM 4")) ||
                       name.contains(QStringLiteral("STORM4")) ||
                       shortName == QStringLiteral("NS4");
    const bool isNsc = name.contains(QStringLiteral("STORM CONNECTIONS")) ||
                       name.contains(QStringLiteral("NARUTO X BORUTO")) ||
                       shortName == QStringLiteral("NSC");
    if (isNs4 || isNsc) return std::nullopt;
    return Problem(msg);
  }
};

}  // namespace

std::vector<std::shared_ptr<const MOBase::IPluginRequirement>>
NscRosterPlugin::requirements() const
{
  std::vector<std::shared_ptr<const MOBase::IPluginRequirement>> out;
  out.push_back(std::make_shared<NscGameRequirement>());
  return out;
}
