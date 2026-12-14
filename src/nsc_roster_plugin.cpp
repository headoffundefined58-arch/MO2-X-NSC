#include "nsc_roster_plugin.h"

#include <QMainWindow>
#include <QShortcut>
#include <QKeySequence>

#include "nsc_roster_editor.h"

NscRosterPlugin::NscRosterPlugin([[maybe_unused]] QObject* parent)
    : MOBase::IPlugin()
{
}

bool NscRosterPlugin::init(MOBase::IOrganizer* organizer)
{
  m_organizer = organizer;
  if (!m_organizer) return false;
  // 只服务 NSC / NS4 两款游戏；其它实例不挂快捷键、完全不介入。
  const QString g = gameShort();
  if (g != QStringLiteral("NSC") && g != QStringLiteral("NS4"))
    return true;

  m_organizer->onUserInterfaceInitialized(
      [this](QMainWindow* window) {
        if (!window) return;
        // WindowShortcut：输入框获得焦点时不抢键（与画廊 F2 一致）。
        auto* sc = new QShortcut(QKeySequence(Qt::Key_F3), window);
        sc->setContext(Qt::WindowShortcut);
        QObject::connect(sc, &QShortcut::activated, this, &NscRosterPlugin::toggleEditor);
      });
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

void NscRosterPlugin::toggleEditor()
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
                                        m_organizer->profileName(), g);
  }
  m_editor->show();
  m_editor->raise();
  m_editor->activateWindow();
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
  return QStringLiteral(
      "Built-in character roster editor for NSC / NS4. Press F3 to drag mod "
      "characters onto page/slot cells; assignments are written back to each "
      "mod's character_config.ini and honored by the C++ compiler. Removes the "
      "dependency on NSC Manager's external roster editor.");
}

MOBase::VersionInfo NscRosterPlugin::version() const
{
  return MOBase::VersionInfo(QStringLiteral("1.0.0"));
}

QList<MOBase::PluginSetting> NscRosterPlugin::settings() const
{
  return {};
}
