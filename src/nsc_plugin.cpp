// nsc_plugin.cpp — MO2 主导的 NSC 安装器（纯 C++，零 Python，零物理写入）
//
// MO2 是唯一管理器。插件只做安装期的事：
//   * 认领 .nsc/.ensc/.uns/.unse/.nus4，原生 7z 解包 + 布局归一化 + 嵌套展开。
//   * 全部内容经 MO2 的 VFSContentLayout 在进程内虚拟成 data_win32，
//     游戏物理根永不写入任何目录/文件（data / data_dlc 之外一律不创建）。
//   * 不编译 CPK、不拉 Python 子进程、不写 moddingapi、不写 overwrite。
//     本游戏的 mod 是 Resources/Files/data/... 散文件，靠 VFS 路由表直接可读。
//
// 不链接整套 uibase：versioninfo.cpp 编成极小静态库，运行时复用 MO2 自带 uibase.dll。
// 隔离：只在 NARUTO X BORUTO / Storm Connections / NSC 实例认领与操作。

#include "nsc_plugin.h"
#include "nsc_conflict_delegate.h"

#include <map>
#include <QAbstractItemModel>
#include <QAbstractItemView>
#include <QApplication>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QAbstractButton>
#include <QMessageBox>
#include <QCheckBox>
#include <QCloseEvent>
#include <QEvent>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QMainWindow>
#include <QProcess>
#include <QTabWidget>
#include <QTimer>
#include <QWidget>
#include <QStringList>
#include <QTemporaryDir>
#include <QTextStream>
#include <QDirIterator>
#include <QDebug>

#include "nsc_arc.h"
#include "nsc_layout.h"
#include "nsc_prepare.h"
#include "nsc_payload.h"
#include "nsc_meta.h"
#include "nsc_right_panel.h"
#include "nsc_cpk.h"
#include "versioninfo.h"

namespace {

// 支持的安装器扩展名：NSC 自有容器 + 常见外层归档。
// 外层归档（zip/7z/rar/001/riomod）只有在内部确实含 NSC/ENSC/UNSE
// 或 NSC 模组布局时才会被本插件认领，否则交回 MO2 普通安装器。
const QStringList kNscExtensions = {
    QStringLiteral("001"),    QStringLiteral("7z"),    QStringLiteral("ensc"),
    QStringLiteral("fomod"),  QStringLiteral("nsc"),   QStringLiteral("nus4"),
    QStringLiteral("rar"),    QStringLiteral("nmod"),  QStringLiteral("unsi"),
    QStringLiteral("unse"),   QStringLiteral("zip"),   QStringLiteral("uns"),
    QStringLiteral("riomod")};

const QStringList kInnerModExtensions = {
    QStringLiteral("nsc"),  QStringLiteral("ensc"), QStringLiteral("uns"),
    QStringLiteral("unse"), QStringLiteral("unsi"), QStringLiteral("nus4")};

bool suffixIn(const QString& fileName, const QStringList& suffixes)
{
  return suffixes.contains(QFileInfo(fileName).suffix().toLower());
}

// QMessageBox 在只有 Yes/No 两个按钮时，窗口右上角 × / Esc 关闭会被 Qt
// 映射成 Rejected，clickedButton() 有时还会残留成 No；仅看 exec() 或
// clickedButton() 无法可靠区分「用户点否」和「用户取消」。
// 这里显式截获 closeEvent / Esc，只要是系统关闭就标记为取消，
// 由 confirmAndCompile() 走 abort game launch，绝不启动游戏。
class NscConfirmBox : public QMessageBox
{
public:
  explicit NscConfirmBox(
      QMessageBox::Icon icon, const QString& title, const QString& text,
      QMessageBox::StandardButtons buttons = QMessageBox::NoButton,
      QWidget* parent = nullptr,
      Qt::WindowFlags flags = Qt::Dialog | Qt::MSWindowsFixedSizeDialogHint)
      : QMessageBox(icon, title, text, buttons, parent, flags), m_cancelled(false)
  {
  }

  bool cancelledByUser() const { return m_cancelled; }

protected:
  void closeEvent(QCloseEvent* event) override
  {
    m_cancelled = true;
    QMessageBox::closeEvent(event);
  }

  void keyPressEvent(QKeyEvent* event) override
  {
    if (event && event->key() == Qt::Key_Escape) {
      m_cancelled = true;
    }
    QMessageBox::keyPressEvent(event);
  }

private:
  bool m_cancelled;
};

// 日志固定在 MO2 根目录（插件 DLL 所在 exe 目录），不再写死 E: 盘。
QString beforeRunLogPath()
{
  return QCoreApplication::applicationDirPath() +
         QStringLiteral("/nsc_before_run.log");
}

bool looksLikeNscLayout(const QString& dir)
{
  if (QFileInfo::exists(dir + QStringLiteral("/mod_config.ini")) ||
      QFileInfo::exists(dir + QStringLiteral("/nsc_mod.json"))) {
    return true;
  }
  for (const QString& d : {QStringLiteral("Characters"), QStringLiteral("Models"),
                           QStringLiteral("Resources"), QStringLiteral("Stages")}) {
    if (QFileInfo(dir + QStringLiteral("/") + d).isDir()) {
      return true;
    }
  }
  return false;
}

// 外层归档是否真的含有 NSC/ENSC/UNSE 内层包或 NSC 模组布局。
bool outerArchiveContainsNsc(const QString& archivePath)
{
  QTemporaryDir tmp;
  if (!tmp.isValid()) {
    return false;
  }
  QString err;
  if (!nsc::Archive::extract(archivePath, tmp.path(), nullptr, &err)) {
    qDebug() << "[NscInstaller] outer probe failed:" << err;
    return false;
  }
  QDirIterator it(tmp.path(), QDir::Files | QDir::Hidden,
                  QDirIterator::Subdirectories);
  while (it.hasNext()) {
    const QString f = it.next();
    if (suffixIn(f, kInnerModExtensions)) {
      return true;
    }
  }
  QDirIterator dit(tmp.path(), QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden,
                   QDirIterator::Subdirectories);
  while (dit.hasNext()) {
    if (looksLikeNscLayout(dit.next())) {
      return true;
    }
  }
  return false;
}

// 读取游戏原版 characode.bin.xfbin 的角色码集合。
// 格式：sof = 0x34 + BE32@0x10；count@sof+4；每条 8 字节，取前 4 字节为码。
// 这张表是自产工作流的第一步产物（从游戏 data1.cpk 提取，见 extract_game_base.py），
// 用它判定模组角色码是「新增 add」还是「对上原版」。
bool loadVanillaCodes(QSet<QString>& out)
{
  // 相对 MO2 根（QCoreApplication::applicationDirPath() = MO2.exe 所在目录）。
  const QString p = QCoreApplication::applicationDirPath() +
                    QStringLiteral("/mod-tools/offline/game_compact_base/characode.bin.xfbin");
  QFile f(p);
  if (!f.open(QIODevice::ReadOnly)) {
    return false;
  }
  const QByteArray d = f.readAll();
  if (d.size() < 0x60) {
    return false;
  }
  auto be32 = [&](int o) -> quint32 {
    return (quint32(uchar(d[o])) << 24) | (quint32(uchar(d[o + 1])) << 16) |
           (quint32(uchar(d[o + 2])) << 8) | quint32(uchar(d[o + 3]));
  };
  const int sof = 0x34 + static_cast<int>(be32(0x10));
  if (sof + 8 > d.size()) {
    return false;
  }
  auto le32 = [&](int o) -> quint32 {
    return quint32(uchar(d[o])) | (quint32(uchar(d[o + 1])) << 8) |
           (quint32(uchar(d[o + 2])) << 16) | (quint32(uchar(d[o + 3])) << 24);
  };
  // characode 的 count 是 LE32（不是 BE32），旧代码用 be32 读到错值。
  const int n = static_cast<int>(le32(sof + 4));
  for (int i = 0; i < n; ++i) {
    const int q = sof + 8 + i * 8;
    if (q + 8 > d.size()) {
      break;
    }
    // 完整 8 字节记录：7 字符 DLC 码（如 8tnr_lx）不能被截成 4 字节。
    QByteArray code = d.mid(q, 8);
    const int z = code.indexOf('\0');
    if (z >= 0) code.truncate(z);
    code = code.trimmed();
    if (!code.isEmpty()) {
      out.insert(QString::fromLatin1(code));
    }
  }
  return !out.isEmpty();
}

// 判断已安装模组的类型。判据按用户要求：
//   * 模组里有「新增角色码」（不在原版 characode 表）→ add_cpk，必须编译 CPK。
//   * 角色码对上原版（替换型，如 1hkg 猿飞日斩）→ loose，散铺即可，不编译。
//   * 模组内没有 NSC 角色结构、只有散资源 → loose，直接解压散铺。
QString classifyInstalledMod(const QString& modDir)
{
  // 舞台模组：带 stage_config.ini（可能埋在 Stages/<name>/ 或已在根），
  // 只做散铺、不编译 CPK。散铺后 xfbin 在 stage/ 下、不含 /data/ 路径，
  // 旧判据会误判成 replace；这里优先识别舞台为 loose。
  {
    QDirIterator sit(modDir, QStringList{QStringLiteral("stage_config.ini")},
                     QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    if (sit.hasNext()) {
      return QStringLiteral("loose");
    }
  }

  // 模组角色码 = Characters/<code>/ 目录名（data 或 data.nsc_shadowed 均可）。
  QStringList modCodes;
  QDir charsDir(modDir + QStringLiteral("/Characters"));
  if (charsDir.exists()) {
    for (const QString& d :
         charsDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
      modCodes << d;
    }
  }

  QSet<QString> vanilla;
  const bool haveVanilla = loadVanillaCodes(vanilla);
  bool hasAdd = false;
  bool hasVanillaChar = false;
  for (const QString& code : modCodes) {
    if (haveVanilla && vanilla.contains(code)) {
      hasVanillaChar = true;
    } else if (!code.isEmpty()) {
      // 找不到原版表时保守当作 add（宁可多编译，不可漏角色）。
      hasAdd = true;
    }
  }
  if (hasAdd) {
    return QStringLiteral("add_cpk");
  }
  if (hasVanillaChar) {
    return QStringLiteral("loose");
  }

  // 没有 Characters/ 结构：看看是不是纯散资源包。
  QDirIterator it(modDir, QDir::Files | QDir::Hidden,
                  QDirIterator::Subdirectories);
  bool hasResourceData = false;
  bool hasLooseData = false;
  while (it.hasNext()) {
    const QString f = it.next();
    const QFileInfo info(f);
    const QString lower = f.toLower();
    if (lower.contains(QStringLiteral("/resources/files/data/")) &&
        info.isFile()) {
      hasResourceData = true;
    }
    if (lower.contains(QStringLiteral("/data/")) && info.isFile() &&
        info.suffix().compare(QStringLiteral("xfbin"), Qt::CaseInsensitive) == 0) {
      hasLooseData = true;
    }
  }
  if (hasResourceData || hasLooseData) {
    return QStringLiteral("loose");
  }
  return QStringLiteral("replace");
}

}  // namespace

NscInstaller::NscInstaller([[maybe_unused]] QObject* parent)
    : IPluginInstallerCustom(), m_Organizer(nullptr)
{
  // IPluginInstallerCustom 直接继承自 QObject，父对象交由插件容器管理，
  // 此处不重复转发 parent（无接受 QObject* 的基类构造函数可用）。
}

bool NscInstaller::init(MOBase::IOrganizer* organizer)
{
  m_Organizer = organizer;
  if (!m_Organizer) {
    return false;
  }

  logLine(QStringLiteral("init: game=%1 short=%2 supported=%3 base=%4")
              .arg(m_Organizer->managedGame() ? m_Organizer->managedGame()->gameName()
                                              : QStringLiteral("<none>"))
              .arg(gameShort())
              .arg(isSupportedGame() ? QStringLiteral("yes") : QStringLiteral("no"))
              .arg(m_Organizer->basePath()));

  // 启动游戏前（MO2 空闲、VFS 尚未计算）跑一遍：把还没编译的 NSC 包就地编译成成品，
  // 再预建 USVFS 目标目录。回调里会先做游戏隔离判断。
  m_Organizer->onAboutToRun([this](const QString&) -> bool {
    return confirmAndCompile();  // 确认后编译；失败返回 false，阻止游戏启动
  });

  // 右侧画廊面板 + 刷新自动补写 nsc_mod.json。
  // 注意：init() 阶段 managedGame() 可能尚未就绪（实测为 nullptr），
  // 游戏隔离判据必须推迟到 UI 就绪 / 定时器回调里执行，不能在这里提前 return。
  m_Organizer->onUserInterfaceInitialized([this](QMainWindow* window) {
    attachRightGallery(window);
    ensureDescriptorsNow();
  });
  const auto refreshAll = [this]() {
    ensureDescriptorsNow();
    // 避免在 MO2 信号派发栈内重入 IModList：下一轮事件循环再刷新缓存。
    QTimer::singleShot(0, this, [this]() {
      refreshNscConflictWhitelist(m_mainWindow, m_Organizer);
    });
  };
  if (auto* modList = m_Organizer->modList()) {
    modList->onModInstalled(
        [refreshAll](MOBase::IModInterface*) { refreshAll(); });
    modList->onModStateChanged(
        [refreshAll](const std::map<QString, MOBase::IModList::ModStates>&) {
          refreshAll();
        });
    modList->onModMoved(
        [refreshAll](const QString&, int, int) { refreshAll(); });
  }
  m_descTimer = new QTimer(this);
  m_descTimer->setInterval(1500);
  connect(m_descTimer, &QTimer::timeout, this,
          &NscInstaller::ensureDescriptorsNow);
  m_descTimer->start();

  return true;
}

namespace {

// 把 MO2 模组列表里显示的文本还原成内部文件夹名。
QString resolveModName(MOBase::IOrganizer* organizer, const QString& display)
{
  if (!organizer || !organizer->modList()) return QString();
  const QString text = display.trimmed();
  if (text.isEmpty()) return QString();
  auto* modList = organizer->modList();
  if (modList->getMod(text)) return text;
  for (const QString& internal : modList->allMods()) {
    if (modList->displayName(internal).compare(text, Qt::CaseInsensitive) == 0) {
      return internal;
    }
  }
  // 分隔行等可能带装饰字符：只做唯一包含匹配。
  QString hit;
  int hits = 0;
  for (const QString& internal : modList->allMods()) {
    if (modList->displayName(internal).contains(text, Qt::CaseInsensitive)) {
      hit = internal;
      ++hits;
    }
  }
  return hits == 1 ? hit : text;
}

}  // namespace

void NscInstaller::attachRightGallery(QMainWindow* window)
{
  // onUserInterfaceInitialized 可能在插件 init() 之前就已经触发过，
  // 导致回调永不调用；此时从顶层窗口里反查 MO2 主窗口。
  if (!window) {
    for (QWidget* w : QApplication::topLevelWidgets()) {
      if (auto* mw = qobject_cast<QMainWindow*>(w)) {
        if (mw->windowTitle().contains(QStringLiteral("Mod Organizer"),
                                       Qt::CaseInsensitive) ||
            mw->objectName() == QLatin1String("MainWindow")) {
          window = mw;
          break;
        }
      }
    }
  }
  if (!window) return;
  m_mainWindow = window;
  if (isSupportedGame()) {
    installNscConflictWhitelist(window, m_Organizer);
  }
  if (m_contentsPanel || !isSupportedGame()) return;

  // 替换右侧「内容」标签页，不新增停靠栏，也不加「画廊」标题。
  // 必须挑「当前可见」的右侧标签栏：MO2 启动期还有隐藏的备用 QTabWidget，
  // 误挂到隐藏 widget 上界面就完全看不到功能。
  QTabWidget* tabs = nullptr;
  int contentsIdx = -1;
  const QRect winGeo = window->geometry();
  const int winMidX = winGeo.x() + winGeo.width() / 2;
  auto isRightSide = [&](QTabWidget* tw) {
    const QPoint gp = tw->mapToGlobal(QPoint(0, 0));
    return tw->isVisible() && tw->width() > 250 && tw->height() > 200 &&
           (gp.x() + tw->width() / 2 > winMidX);
  };
  for (QTabWidget* tw : window->findChildren<QTabWidget*>()) {
    QStringList labels;
    for (int i = 0; i < tw->count(); ++i) labels << tw->tabText(i).trimmed();
    const QPoint gp = tw->mapToGlobal(QPoint(0, 0));
    QString info = QStringLiteral("ui: QTabWidget %1 ptr=%2 visible=%3 right=%4"
                                  " pos=(%5,%6) size=%7x%8 parent=%9 tabs=[%10]")
                       .arg(tw->objectName())
                       .arg(reinterpret_cast<quintptr>(tw))
                       .arg(tw->isVisible() ? 1 : 0)
                       .arg(isRightSide(tw) ? 1 : 0)
                       .arg(gp.x())
                       .arg(gp.y())
                       .arg(tw->width())
                       .arg(tw->height())
                       .arg(tw->parentWidget() ? tw->parentWidget()->objectName()
                                               : QStringLiteral("<none>"))
                       .arg(labels.join(QStringLiteral(",")));
    logLine(info);
    if (!isRightSide(tw)) continue;
    const bool hasData = labels.contains(QStringLiteral("数据")) ||
                         labels.contains(QStringLiteral("Data"),
                                         Qt::CaseInsensitive);
    const bool hasSaves = labels.contains(QStringLiteral("存档")) ||
                          labels.contains(QStringLiteral("Saves"),
                                          Qt::CaseInsensitive);
    if (hasData && hasSaves) {
      tabs = tw;
      break;
    }
  }
  if (!tabs) {
    logLine(QStringLiteral("ui: visible right QTabWidget not ready"));
    return;
  }
  // MO2 会在刷新时重建「内容」页宿主，但不删除标签本身；直接复用现有「内容」页，
  // 只在完全没有该页的新实例里补一个，避免与 MO2 相互删页导致反复重建。
  for (int i = 0; i < tabs->count(); ++i) {
    const QString label = tabs->tabText(i).trimmed();
    if (label == QStringLiteral("内容") ||
        label.compare(QStringLiteral("Contents"), Qt::CaseInsensitive) == 0) {
      contentsIdx = i;
      break;
    }
  }
  if (contentsIdx < 0) {
    contentsIdx = tabs->insertTab(0, new QWidget(tabs), QStringLiteral("内容"));
    logLine(QStringLiteral("ui: created Contents tab ptr=%1")
                .arg(reinterpret_cast<quintptr>(tabs)));
  }
  if (!m_contentsHost) tabs->setCurrentIndex(contentsIdx);

  // 直接在「内容」页原控件上覆盖面板：MO2 会在选模组时重新 raise
  // 自己的 ModInfo 控件，removeTab/insertTab 会被它盖住；覆盖 + 定期 raise 最稳。
  QWidget* host = tabs->widget(contentsIdx);
  if (!host) {
    logLine(QStringLiteral("ui: Contents widget is null"));
    return;
  }
  for (QObject* child : host->children()) {
    if (auto* w = qobject_cast<QWidget*>(child)) w->hide();
  }

  // 挂钩 MO2 左侧模组列表选中变化，驱动对应忍者时装头像高亮与滚动。
  QAbstractItemView* modView = nullptr;
  for (QAbstractItemView* v : window->findChildren<QAbstractItemView*>()) {
    if (qobject_cast<QHeaderView*>(v)) continue;
    if (v->objectName().contains(QStringLiteral("modList"),
                                 Qt::CaseInsensitive)) {
      modView = v;
      break;
    }
  }
  auto* panel = new NscRightPanel(m_Organizer, gameShort(), modView, host);
  panel->setGeometry(host->rect());
  panel->raise();
  panel->show();
  m_contentsHost = host;
  m_contentsPanel = panel;
  host->installEventFilter(this);

  if (modView && modView->selectionModel()) {
    auto applySelection = [this, panel](const QModelIndex& idx) {
      if (!idx.isValid()) return;
      const QString text =
          idx.model()->data(idx.siblingAtColumn(0), Qt::DisplayRole).toString();
      panel->selectMod(resolveModName(m_Organizer, text));
    };
    connect(modView->selectionModel(), &QItemSelectionModel::currentChanged,
            panel, applySelection);
    connect(modView, &QAbstractItemView::doubleClicked, panel,
            [this, panel](const QModelIndex& idx) {
              if (!idx.isValid()) return;
              const QString text =
                  idx.model()->data(idx.siblingAtColumn(0), Qt::DisplayRole).toString();
              panel->scrollToMod(resolveModName(m_Organizer, text));
            });
    applySelection(modView->selectionModel()->currentIndex());
    logLine(QStringLiteral("ui: Contents tab overlaid, mod list hooked: ") +
            modView->objectName());
  } else {
    logLine(QStringLiteral("ui: Contents tab overlaid, mod list NOT found"));
  }
}

void NscInstaller::syncContentsOverlay()
{
  if (!m_contentsHost || !m_contentsPanel) return;
  // MO2 刷新时会重建「内容」页宿主；宿主被替换时重新覆盖新宿主。
  QTabWidget* owner = qobject_cast<QTabWidget*>(m_contentsHost->parentWidget());
  bool stale = !owner || owner->indexOf(m_contentsHost) < 0;
  if (!stale) {
    for (int i = 0; i < owner->count(); ++i) {
      const QString label = owner->tabText(i).trimmed();
      if (label == QStringLiteral("内容") ||
          label.compare(QStringLiteral("Contents"), Qt::CaseInsensitive) == 0) {
        if (owner->widget(i) != m_contentsHost) stale = true;
        break;
      }
    }
  }
  if (stale) {
    logLine(QStringLiteral("ui: Contents host rebuilt, re-attaching"));
    m_contentsPanel->deleteLater();
    m_contentsPanel = nullptr;
    m_contentsHost = nullptr;
    attachRightGallery(m_mainWindow);
    return;
  }
  const QRect hostRect = m_contentsHost->rect();
  if (m_contentsPanel->geometry() != hostRect) {
    m_contentsPanel->setGeometry(hostRect);
  }
  for (QObject* child : m_contentsHost->children()) {
    if (auto* w = qobject_cast<QWidget*>(child); w && w != m_contentsPanel) {
      if (w->isVisible()) w->hide();
    }
  }
  if (!m_contentsPanel->isVisible()) m_contentsPanel->show();
  m_contentsPanel->raise();
}

bool NscInstaller::eventFilter(QObject* obj, QEvent* event)
{
  if (obj == m_contentsHost &&
      (event->type() == QEvent::Resize || event->type() == QEvent::Show)) {
    syncContentsOverlay();
  }
  return QObject::eventFilter(obj, event);
}

void NscInstaller::ensureDescriptorsNow()
{
  if (!isSupportedGame() || !m_Organizer) {
    return;
  }
  if (!m_contentsPanel) {
    attachRightGallery(m_mainWindow);
  } else {
    syncContentsOverlay();
  }
  const int created =
      nsc::ensureNscModJsonAll(m_Organizer->basePath() + QStringLiteral("/mods"));
  if (created > 0) {
    logLine(QStringLiteral("refresh: created %1 nsc_mod.json").arg(created));
  }
}

void NscInstaller::logLine(const QString& message)
{
  const QString line = QDateTime::currentDateTime().toString(
      QStringLiteral("HH:mm:ss.zzz")) + QStringLiteral(" ") + message;
  qDebug() << "[NscInstaller]" << message;
  // 日志落在 MO2 根目录，路径基准随 MO2 安装位置变化，不写死盘符。
  const QString logPath = beforeRunLogPath();
  QFile f(logPath);
  if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
    QTextStream ts(&f);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    ts.setEncoding(QStringConverter::Utf8);
#else
    ts.setCodec("UTF-8");
#endif
    ts << line << Qt::endl;
  }
}

QString NscInstaller::name() const
{
  return QStringLiteral("NscInstaller");
}

QString NscInstaller::author() const
{
  return QStringLiteral("Icarus");
}

QString NscInstaller::description() const
{
  return QStringLiteral(
      "Install NSC/ENSC mods for NARUTO X BORUTO (Storm Connections): flatten "
      "NSC workspace layouts, decrypt encrypted NUCC payloads, and merge global "
      "parameter tables. Only active for NSC game instances.");
}

MOBase::VersionInfo NscInstaller::version() const
{
  return MOBase::VersionInfo(QStringLiteral("4.9.1"));
}

QList<MOBase::PluginSetting> NscInstaller::settings() const
{
  return {
      MOBase::PluginSetting(QStringLiteral("pythonPath"),
                            QStringLiteral("Path to the python interpreter used to "
                                          "run the unpack/compile scripts (empty = "
                                          "auto-detect from PATH)."),
                            QStringLiteral("")),
      MOBase::PluginSetting(
          QStringLiteral("toolchainDir"),
          QStringLiteral("Directory containing nsc_unpack.py and "
                        "nsc_to_datawin32.py (empty = auto-detect)."),
          QStringLiteral(""))};
}

unsigned int NscInstaller::priority() const
{
  // 只在「归档打不开、只拿到文件名」的那条路径上起作用（那时我们会认领扩展名）。
  return 100;
}

bool NscInstaller::isSupportedGame() const
{
  if (!m_Organizer) {
    return false;
  }
  const MOBase::IPluginGame* game = m_Organizer->managedGame();
  if (!game) {
    return false;
  }
  const QString name = game->gameName().toUpper();
  const QString shortName = game->gameShortName();

  // NSC —— NARUTO X BORUTO / Storm Connections / NSUNSC
  if (name.contains(QStringLiteral("STORM CONNECTIONS")) ||
      name.contains(QStringLiteral("NARUTO X BORUTO")) ||
      shortName.compare(QStringLiteral("NSC"), Qt::CaseInsensitive) == 0) {
    return true;
  }
  // NS4 —— NARUTO SHIPPUDEN Ultimate Ninja STORM 4 / NSUNS4
  if (name.contains(QStringLiteral("STORM 4")) ||
      name.contains(QStringLiteral("STORM4")) ||
      shortName.compare(QStringLiteral("NS4"), Qt::CaseInsensitive) == 0) {
    return true;
  }
  return false;
}

QString NscInstaller::gameShort() const
{
  if (!m_Organizer) {
    return QStringLiteral("NSC");
  }
  const MOBase::IPluginGame* game = m_Organizer->managedGame();
  if (!game) {
    return QStringLiteral("NSC");
  }
  const QString name = game->gameName().toUpper();
  if (name.contains(QStringLiteral("STORM 4")) ||
      name.contains(QStringLiteral("STORM4")) ||
      game->gameShortName().compare(QStringLiteral("NS4"),
                                    Qt::CaseInsensitive) == 0) {
    return QStringLiteral("NS4");
  }
  return QStringLiteral("NSC");
}

std::set<QString> NscInstaller::supportedExtensions() const
{
  std::set<QString> exts;
  for (const QString& e : kNscExtensions) {
    exts.insert(e);
  }
  return exts;
}

bool NscInstaller::isArchiveSupported(const QString& archiveName) const
{
  const QString ext = QFileInfo(archiveName).suffix().toLower();
  return kNscExtensions.contains(ext);
}

// 归档树版本的认领判定：**故意返回 false**。
//
// 想按「包内结构」认领（Characters/、mod_config.ini……）就必须遍历 IFileTree，而
// IFileTree::size()/at()/begin() 全部内联转发到 `entries()`——它是**非虚**函数、
// 定义在 uibase.dll 里、没有导出到我们手上（本插件不链接 uibase.lib，见 CMakeLists）。
// 一调用就是 LNK2019（实测：unresolved external ... entries@IFileTree@MOBase）。
//
// 所以不跟 Simple Installer 抢归档：让 MO2 自己解开（.nsc 就是 zip），装完由
// onInstallationEnd 就地编译；万一 MO2 没通知到，启动前的 sweep 还会兜一次。
// 字符串重载（能拿到归档文件名）仍然认领扩展名，覆盖「不是 zip、MO2 打不开」的包。
bool NscInstaller::isArchiveSupported(
    std::shared_ptr<const MOBase::IFileTree> tree) const
{
  Q_UNUSED(tree);
  return false;
}

MOBase::IPluginInstaller::EInstallResult NscInstaller::install(
    MOBase::GuessedValue<QString>& modName, QString /*gameName*/,
    const QString& archiveName, const QString& version, int nexusID)
{
  if (!isSupportedGame()) {
    // 不是 NSC/NS4 实例：明确放弃，让 MO2 交给其它安装器，绝不影响其它游戏。
    return MOBase::IPluginInstaller::RESULT_NOTATTEMPTED;
  }

  // 外层归档（zip/7z/rar/001/riomod）先探测内容：只有里面真的有
  // NSC/ENSC/UNSE 或 NSC 模组布局才接管，否则交回 MO2 普通安装器，
  // 避免把玩家的普通压缩包全部劫走。
  const QString suffix = QFileInfo(archiveName).suffix().toLower();
  if ((suffix == QLatin1String("zip") || suffix == QLatin1String("7z") ||
       suffix == QLatin1String("rar") || suffix == QLatin1String("001") ||
       suffix == QLatin1String("riomod")) &&
      !outerArchiveContainsNsc(archiveName)) {
    logLine(QStringLiteral("install: skip outer archive without NSC payload: ") +
            archiveName);
    return MOBase::IPluginInstaller::RESULT_NOTATTEMPTED;
  }

  // 给一个默认 mod 名（去掉扩展名）。
  if (modName->isEmpty()) {
    modName.update(QFileInfo(archiveName).completeBaseName(),
                   MOBase::GUESS_GOOD);
  }

  // 创建 MO2 mod（已存在会弹合并/重命名对话框；必须在主线程 → install() 本就在主线程）。
  MOBase::IModInterface* mod = m_Organizer->createMod(modName);
  if (!mod) {
    return MOBase::IPluginInstaller::RESULT_CANCELED;
  }

  const QString modDir = mod->absolutePath();
  if (!version.isEmpty()) {
    mod->setVersion(MOBase::VersionInfo(version));
  }
  if (nexusID > 0) {
    mod->setNexusID(nexusID);
  }

  // 原生解包（7z.dll）+ 布局归一化，不再依赖 Python 解释器。
  qDebug() << "[NscInstaller] unpacking" << archiveName << "->" << modDir;
  logLine(QStringLiteral("install: %1 -> %2").arg(archiveName, modDir));
  if (!unpackMod(archiveName, modDir)) {
    logLine(QStringLiteral("unpack failed: ") + archiveName);
    qWarning() << "[NscInstaller] unpack failed:" << archiveName;
    return MOBase::IPluginInstaller::RESULT_FAILED;
  }

  // 作者信息：仅在自定义安装器真正接管的归档上需要（.uns 等 zip 多由
  // Simple installer 处理，走 onInstallationEnd；这里兜底）。
  const QStringList installMetaActs = nsc::applyMetadata(modDir);
  for (const QString& a : installMetaActs) {
    logLine(QStringLiteral("  metadata: ") + a);
  }

  // 安装时即编译：把需要编译的 mod 就地编译成「成品」——
  //   合并后的整表 + 该 mod 自己的资产，按 data_win32 相对布局铺好。
  //   这个 mod 在 MO2 里就是成品，启用即可玩；不做全局合并包，也不禁用源 mod。
  compileModInPlace(modDir);

  // 刷新 mod 列表，让新解包出来的文件立即可见。
  m_Organizer->refresh(false);
  return MOBase::IPluginInstaller::RESULT_SUCCESS;
}

void NscInstaller::onInstallationEnd(MOBase::IPluginInstaller::EInstallResult result,
                                     MOBase::IModInterface* newMod)
{
  // 不管归档最后是哪个安装器处理的（我们的 / Simple / BAIN / FOMOD……），装完都在这儿收尾：
  // 只要是原样解包的 NSC 包，就地编译成成品。这是「装完即编译」最可靠的挂点。
  if (result != MOBase::IPluginInstaller::RESULT_SUCCESS || !newMod) {
    return;
  }
  if (!isSupportedGame()) {
    return;
  }
  const QString modDir = newMod->absolutePath();
  logLine(QStringLiteral("installation finished: %1 -> %2").arg(newMod->name(), modDir));

  const QString backup = layoutBackupRoot();
  const QStringList nested = nsc::Prepare::expandNested(modDir, backup);
  for (const QString& n : nested) {
    logLine(QStringLiteral("  installation: nested ") + n);
  }
  // 【2026-11-22 修复】无条件做布局归一化。
  // 之前只在 nested 非空时剥壳 —— 但「头文件夹已解包、mod 根只剩一个
  // <头文件夹>/」的情况没有归档可展开，nested 为空，剥壳被跳过，
  // dirLooksLikeNscPackage 认不出 → 既不剥壳也不编译（日志显示
  // "installation: nested ..." 后直接 "skip (not an NSC package)"，无 layout 动作）。
  // 现在无论有没有 nested 都跑一次 normalizeOne：它会剥掉单一头文件夹、
  // 折叠重复目录、归位散落 xfbin，是幂等的。
  const QStringList acts = nsc::Layout::normalizeOne(modDir, backup);
  for (const QString& a : acts.mid(0, 12)) {
    logLine(QStringLiteral("  installation: layout ") + a);
  }
  if (!acts.isEmpty() || !nested.isEmpty()) {
    // 让新展开出来的文件立刻在 MO2 里可见（vfs/冲突视图依赖这层刷新）。
    if (m_Organizer) {
      m_Organizer->refresh(false);
    }
  }

  // 最后一步：把 NSC 工作区路径展平成 VFS 可散读结构，并解密 NUCC payload。
  // 这一步在 Sage Kabuto / 九尾之力上实测是「生效」与「没反应」的分界线。
  preparePayload(modDir, QStringLiteral("install"));

  // 分类并写 nsc_mod.json，供 MO2 侧识别 add 角色（需 CPK 编译）与散铺模组。
  const QString kind = classifyInstalledMod(modDir);
  QFile meta(modDir + QStringLiteral("/nsc_mod.json"));
  if (meta.open(QIODevice::WriteOnly | QIODevice::Text)) {
    const QByteArray json =
        "{\n  \"kind\": \"" + (kind == QLatin1String("add_cpk") ? QByteArray("add") : kind.toUtf8()) +
        "\",\n  \"name\": \"" + QFileInfo(modDir).fileName().toUtf8() +
        "\",\n  \"version\": \"\",\n  \"needsCpk\": " +
        (kind == QLatin1String("add_cpk") ? "true" : "false") +
        ",\n  \"globalOverrides\": false\n}\n";
    meta.write(json);
    meta.close();
  }
  logLine(QStringLiteral("  installation payload kind: ") + kind);

  // 作者信息写进 MO2：读 mod_config.ini -> meta.ini + mod_icon.png -> thumbnail.png。
  // 必须在 preparePayload 之后（头文件夹可能刚被剥掉），并在此处同步一次，
  // 让用户装完当即在模组列表看到作者、版本、介绍与封面，无需重启。
  const QStringList metaActs = nsc::applyMetadata(modDir);
  for (const QString& a : metaActs) {
    logLine(QStringLiteral("  metadata: ") + a);
  }

  // 安装即把展示资产（介绍 ini/json + 图标/缩略 PNG）移入画廊缓存，
  // 保持 PNG 原名、不动游戏数据目录；画廊展示时统一读 cache。
  const QStringList galleryActs = nsc::harvestGalleryAssets(modDir);
  for (const QString& a : galleryActs) {
    logLine(QStringLiteral("  gallery: ") + a);
  }

  compileModInPlace(modDir);
}

bool NscInstaller::compileModInPlace(const QString& modDir)
{
  // VFS 直读散文件，不再编译 CPK / 不再拉 Python 子进程。
  Q_UNUSED(modDir);
  return true;
}

void NscInstaller::preparePayload(const QString& modDir, const QString& label)
{
  // 原始 NSC 模组（带 mod_config.ini，且有 Characters/<code>/data 或
  // Models/<code>/data 碎片）必须保留原始结构供编译器读取。
  // 无条件展平会破坏它：mod_config 被移走、碎片变 data.nsc_shadowed、
  // 资源散到模组根 —— 这正是"注册失败/角色丢失"的根源。
  // mod_config.ini 会被 MO2/安装流程删除，不可靠。改用内容判据：
  // 存在 Characters/<code>/data/ 或 Models/<code>/data/ 且含 PSP 碎片 = NSC 源文件。
  // 散铺模组只有 data.nsc_shadowed/，没有原始 data/，不会被误判。
  bool nscFrag = false;
  for (const QString& top : {QStringLiteral("Characters"), QStringLiteral("Models")}) {
    QDir root(modDir + QStringLiteral("/") + top);
    if (!root.exists()) continue;
    for (const QString& d : root.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
      if (QFileInfo::exists(root.filePath(d) + QStringLiteral("/data/spc/playerSettingParam.bin.xfbin")) ||
          QFileInfo::exists(root.filePath(d) + QStringLiteral("/data.nsc_shadowed/spc/playerSettingParam.bin.xfbin"))) {
        nscFrag = true; break;
      }
    }
    if (nscFrag) break;
  }
  if (nscFrag) {
    logLine(QStringLiteral("  payload[%1]: skipped (NSC source with data/ fragments)").arg(label));
    return;
  }

  const QString backup = layoutBackupRoot();
  QStringList actions = nsc::Payload::normalizeAssets(modDir, backup);
  const int decrypted = nsc::Payload::decryptEncrypted(modDir, backup, actions);
  if (actions.isEmpty()) {
    return;
  }

  logLine(QStringLiteral("  payload[%1]: %2 action(s), decrypted=%3")
              .arg(label)
              .arg(actions.count())
              .arg(decrypted));
  for (const QString& a : actions.mid(0, 12)) {
    logLine(QStringLiteral("    ") + a);
  }
}

bool NscInstaller::confirmAndCompile()
{
  if (!isSupportedGame()) return true;

  const QString base = m_Organizer->basePath();
  const QString profile = m_Organizer->profileName();

  // 与 exe 判据一致：只列“已启用且需编译”的 ADD（character_config.ini/model_config.ini）。
  QStringList addMods;
  for (const QString& name : nsc::Prepare::enabledMods(base, profile)) {
    const QString modDir = base + QStringLiteral("/mods/") + name;
    if (!QFileInfo(modDir).isDir()) continue;
    QDirIterator it(modDir,
                    QStringList{QStringLiteral("character_config.ini"),
                                QStringLiteral("model_config.ini")},
                    QDir::Files, QDirIterator::Subdirectories);
    if (it.hasNext()) addMods.append(name);
  }

  // “记住该选项”仅本次 MO2 会话（进程）有效，重启 MO2 会重新询问。
  static int remembered = -1;  // -1=未记住, 1=编译并进, 0=不编译直接进
  bool proceed = true;
  if (!addMods.isEmpty()) {
    if (remembered >= 0) {
      proceed = (remembered == 1);
      logLine(QStringLiteral("before-run: remembered choice=%1 (this session)")
                  .arg(proceed ? QStringLiteral("yes") : QStringLiteral("no")));
    } else {
      NscConfirmBox box(QMessageBox::Question, QStringLiteral("NSC 模组启动确认"),
                        QStringLiteral("已启用以下需要编译的 NSC 模组：\n  ")
                            + addMods.join(QStringLiteral("\n  "))
                            + QStringLiteral("\n\n是否继续（编译后进游戏）？"),
                        QMessageBox::Yes | QMessageBox::No);
      QCheckBox cb(QStringLiteral("记住该选项（仅本次 MO2 会话有效）"));
      box.setCheckBox(&cb);
      // 三种结果必须彻底分开：
      //   是(Yes)      -> 编译后进游戏
      //   否(No)       -> 不编译，沿用旧产物直接进游戏
      //   右上角×/Esc  -> 取消启动（不编译也不进游戏）
      // 实测：只靠 exec() / clickedButton() 不可靠——Qt 会把 ×/Esc 关闭映射成
      // Rejected，clickedButton() 还可能残留成 No，导致实际走成「否」并启动游戏。
      // NscConfirmBox 显式记录系统关闭/Esc，这里优先判断它。
      const int answer = box.exec();
      QAbstractButton* clicked = box.clickedButton();
      const QString clickedText =
          clicked ? clicked->text() : QStringLiteral("<none>");
      if (box.cancelledByUser() || clicked == nullptr) {
        // × / Esc / 其它无按钮关闭：取消启动，且不写 remembered（「记住」只对 是/否 有效）。
        logLine(QStringLiteral("before-run: dialog cancelled (answer=%1 clicked=%2) -> abort game launch")
                    .arg(answer)
                    .arg(clickedText));
        return false;
      }
      if (clicked == box.button(QMessageBox::Yes)) {
        proceed = true;
      } else if (clicked == box.button(QMessageBox::No)) {
        proceed = false;
      } else {
        logLine(QStringLiteral("before-run: dialog cancelled (answer=%1 clicked=%2) -> abort game launch")
                    .arg(answer)
                    .arg(clickedText));
        return false;
      }
      if (cb.isChecked()) remembered = proceed ? 1 : 0;
    }
  } else {
    logLine(QStringLiteral("before-run: no enabled ADD, skip confirm"));
  }

  logLine(QStringLiteral("before-run: confirm proceed=%1 addMods=%2")
              .arg(proceed ? QStringLiteral("yes") : QStringLiteral("no"))
              .arg(addMods.size()));
  if (!proceed) return true;  // 选否：不编译，直接进游戏
  return runCompileBeforeRun();
}

bool NscInstaller::runCompileBeforeRun()
{
  if (!isSupportedGame()) {
    return true;  // 非 NSC 实例不干预启动
  }

  const QString base = m_Organizer->basePath();
  const QString profile = m_Organizer->profileName();
  const QString game = gameShort();
  const QString backup = layoutBackupRoot();
  // 诊断日志：每次启动先清空，只记录本次卡死点。
  {
    const QString logPath = beforeRunLogPath();
    QFile::remove(logPath);
  }
  logLine(QStringLiteral("before-run: start (profile=%1, game=%2)").arg(profile, game));

  // ---- 原生步骤 1：展开嵌套归档（zip 里套 .nsc）——MO2 只解最外层。----
  const QStringList enabled = nsc::Prepare::enabledMods(base, profile);
  logLine(QStringLiteral("  step1 expandNested: %1 enabled mods").arg(enabled.size()));

  // 画廊缓存与 modlist 严格同步：新增模组建空目录，删除模组连内容一起清掉。
  // 缓存目录名用 sanitize 后的 modlist 名；不影响游戏数据，也不生成 thumbnail.png。
  const QStringList cacheSync = nsc::syncGalleryCacheFolders(base + QStringLiteral("/mods"));
  if (!cacheSync.isEmpty()) {
    logLine(QStringLiteral("  gallery cache sync: %1 action(s)").arg(cacheSync.count()));
    for (const QString& a : cacheSync.mid(0, 12)) {
      logLine(QStringLiteral("    ") + a);
    }
  }
  int expanded = 0;
  for (const QString& name : enabled) {
    const QString modDir = base + QStringLiteral("/mods/") + name;
    if (!QFileInfo(modDir).isDir()) {
      continue;
    }
    const QStringList done = nsc::Prepare::expandNested(modDir, backup);
    if (!done.isEmpty()) {
      ++expanded;
      logLine(QStringLiteral("  expanded %1: %2").arg(name, done.join(QLatin1Char(','))));
    }
  }

  logLine(QStringLiteral("  step1 done (expanded=%1)").arg(expanded));
  // ---- 原生步骤 2：布局归一化（重名目录折叠 / 包壳上移 / 散文件归位）。----
  logLine(QStringLiteral("  step2 normalizeProfile: begin"));
  const QStringList layoutActions = nsc::Layout::normalizeProfile(base, profile, backup);
  if (!layoutActions.isEmpty()) {
    logLine(QStringLiteral("  layout: %1 action(s)").arg(layoutActions.count()));
    for (const QString& a : layoutActions.mid(0, 12)) {
      logLine(QStringLiteral("    ") + a);
    }
  }

  // ---- 原生步骤 2.5：VFS 成品化兜底 ----
  // 安装钩子没覆盖到的旧 mod（例如手动拷进来的 Sage/九尾之力）在这里补齐：
  // 展平 Resources/Files/data，解密加密 NUCC。两者都幂等。
  logLine(QStringLiteral("  step2 done (%1 actions)").arg(layoutActions.count()));
  int payloadMods = 0;
  int metaMods = 0;
  int galleryMods = 0;
  ensureDescriptorsNow();
  logLine(QStringLiteral("  step2.5 preparePayload: begin"));
  for (const QString& name : enabled) {
    const QString modDir = base + QStringLiteral("/mods/") + name;
    if (!QFileInfo(modDir).isDir()) {
      continue;
    }
    logLine(QStringLiteral("    payload[") + name + QStringLiteral("] begin"));
    preparePayload(modDir, QStringLiteral("before-run"));
    logLine(QStringLiteral("    payload[") + name + QStringLiteral("] done"));

    // 启动前补齐画廊缓存：把模组里遗漏的 mod_config.ini / mod_icon.png 移入 cache。
    // 画廊只认 cache 里的介绍和图片；这里幂等补一次，安装时漏掉的也能显示。
    const QStringList galleryActs = nsc::harvestGalleryAssets(modDir);
    if (!galleryActs.isEmpty()) {
      ++galleryMods;
      for (const QString& a : galleryActs.mid(0, 6)) {
        logLine(QStringLiteral("  gallery[%1]: %2").arg(name, a));
      }
    }

    // 已装模组补写作者信息：安装钩子只覆盖「新装」的那一次，旧 mod 或
    // 手动拷进来的 mod 没走过。启动前幂等补一次，MO2 列表即可显示
    // mod_config.ini 的作者 / 版本 / 介绍与 mod_icon.png 封面。
    const QStringList metaActs = nsc::applyMetadata(modDir);
    if (!metaActs.isEmpty()) {
      ++metaMods;
      for (const QString& a : metaActs.mid(0, 4)) {
        logLine(QStringLiteral("  metadata[%1]: %2").arg(name, a));
      }
    }
    ++payloadMods;
  }
  logLine(QStringLiteral("  payload: checked %1 enabled mod(s), metadata on %2, gallery on %3")
              .arg(payloadMods)
              .arg(metaMods)
              .arg(galleryMods));

  // ---- 步骤 2.8：交给 NSC 编译工具（NscCompiler.exe，反射 NSC 原生编译）----
  // 用户要求：编译全部交给 NSC，算法/速度必须与 NSC 管理器一致。插件只负责
  // 把启用的 ADD 模组交给工具。exe 放 MO2 程序根，路径写死在程序根目录。
  {
    const QString appDir = QCoreApplication::applicationDirPath();
    const QString exe = appDir + QStringLiteral("/NscCompiler.exe");
    const QString gameRoot = gameRootPath();
    if (!QFileInfo::exists(exe)) {
      logLine(QStringLiteral("  step2.8 FAIL: compiler not found: ") + exe);
      QMessageBox::critical(nullptr, QStringLiteral("NSC 编译失败"),
          QStringLiteral("找不到编译工具：\n%1\n\n已阻止游戏启动。").arg(exe));
      return false;
    }
    if (gameRoot.isEmpty()) {
      logLine(QStringLiteral("  step2.8 FAIL: game root unresolved"));
      QMessageBox::critical(nullptr, QStringLiteral("NSC 编译失败"),
          QStringLiteral("无法解析游戏根目录，已阻止游戏启动。"));
      return false;
    }

    logLine(QStringLiteral("  step2.8 compile via NscCompiler.exe (NSC native)"));
    logLine(QStringLiteral("    exe=%1 game=%2 base=%3 profile=%4")
                .arg(exe, gameRoot, base, profile));

    QProcess proc;
    proc.setProgram(exe);
    proc.setArguments(QStringList() << gameRoot << base << profile);
    proc.setWorkingDirectory(appDir);
    proc.setProcessChannelMode(QProcess::MergedChannels);
    proc.start();
    if (!proc.waitForStarted(10000)) {
      logLine(QStringLiteral("    compile FAIL: exe did not start: ") + proc.errorString());
      QMessageBox::critical(nullptr, QStringLiteral("NSC 编译失败"),
          QStringLiteral("编译工具无法启动：\n%1\n\n已阻止游戏启动。").arg(proc.errorString()));
      return false;
    }
    const bool finished = proc.waitForFinished(5 * 60 * 1000);
    const QByteArray out = proc.readAllStandardOutput();
    const QString outText = QString::fromLocal8Bit(out);
    const QStringList outLines = outText.split(QLatin1Char('\n'));
    for (int i = 0; i < outLines.size() && i < 60; ++i) {
      if (!outLines.at(i).trimmed().isEmpty())
        logLine(QStringLiteral("    [nsc] ") + outLines.at(i).trimmed());
    }
    if (!finished) {
      logLine(QStringLiteral("    compile FAIL: timeout (5min), killing exe"));
      proc.kill();
      proc.waitForFinished(2000);
      QMessageBox::critical(nullptr, QStringLiteral("NSC 编译失败"),
          QStringLiteral("编译超时（5 分钟），已阻止游戏启动。\n详情见 nsc_compiler.log。"));
      return false;
    }
    const int code = proc.exitCode();
    logLine(QStringLiteral("    compile exit code=%1").arg(code));
    if (code != 0) {
      logLine(QStringLiteral("    compile FAIL: exit code != 0"));
      QMessageBox::critical(nullptr, QStringLiteral("NSC 编译失败"),
          QStringLiteral("NSC 编译失败（退出码 %1）。\n已阻止游戏启动，避免用错误产物进入游戏。\n\n详情见 MO2 根目录 nsc_compiler.log。").arg(code));
      return false;
    }
    logLine(QStringLiteral("  step2.8 compile OK"));
  }

  // ---- ADD 目录不进 VFS：由 MO2 实例 ini 的 [VFSContentLayout] skip_dirs 负责 ----
  // 用户硬性要求：ADD 类型 NSC 模组（含 character_config.ini/model_config.ini 的）
  // 在 MO2 里只作为「编译目标标记」启用；其 Characters/Resources/Screenshots/Stages
  // 四目录绝不能被 VFS 散铺进 data_win32，只读编译产物 CPK。
  // 已废弃 4.8.3 的 shadowCompiledWorkspace 改名方案（用户明确不要 shadowed），
  // 改由 skip_dirs="Characters;Resources;Screenshots;Stages" 在 VFS 层硬性排除。

  logLine(QStringLiteral("before-run: finished (NSC native compile via exe)"));
  return true;
}

void NscInstaller::shadowCompiledWorkspace()
{
  const QString base = m_Organizer->basePath();
  const QString profile = m_Organizer->profileName();
  int shadowed = 0;

  // 只处理启用且参与编译的 ADD（character_config.ini / model_config.ini），与 exe 判据一致。
  for (const QString& name : nsc::Prepare::enabledMods(base, profile)) {
    const QString modDir = base + QStringLiteral("/mods/") + name;
    if (!QFileInfo(modDir).isDir()) {
      continue;
    }
    QDirIterator cfg(modDir,
                     QStringList{QStringLiteral("character_config.ini"),
                                 QStringLiteral("model_config.ini")},
                     QDir::Files, QDirIterator::Subdirectories);
    if (!cfg.hasNext()) {
      continue;  // 纯散铺模组：data 是资产，不能遮蔽
    }

    for (const QString& top : {QStringLiteral("Characters"), QStringLiteral("Models")}) {
      QDir root(modDir + QLatin1Char('/') + top);
      if (!root.exists()) {
        continue;
      }
      for (const QFileInfo& idDir :
           root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        const QString dataDir = idDir.absoluteFilePath() + QStringLiteral("/data");
        if (!QFileInfo(dataDir).isDir()) {
          continue;
        }
        const QString shadow = dataDir + QStringLiteral(".nsc_shadowed");
        if (QFileInfo(shadow).exists()) {
          continue;  // 已遮蔽，幂等
        }
        if (QDir().rename(dataDir, shadow)) {
          ++shadowed;
          logLine(QStringLiteral("  shadow: %1/%2/%3/data -> .nsc_shadowed")
                      .arg(name, top, idDir.fileName()));
        } else {
          logLine(QStringLiteral("  shadow FAIL: ") + dataDir);
        }
      }
    }
  }
  logLine(QStringLiteral("  step2.9 shadowCompiledWorkspace: %1 dir(s)").arg(shadowed));
}

QString NscInstaller::gameRootPath() const
{
  if (!m_Organizer) {
    return QString();
  }
  const MOBase::IPluginGame* game = m_Organizer->managedGame();
  if (!game) {
    return QString();
  }
  QString root;
  try {
    root = game->gameDirectory().absolutePath();
  } catch (...) {
    return QString();
  }
  return root;
}

QString NscInstaller::layoutBackupRoot() const
{
  // 布局归一化时冲突文件挪这里（不硬删）；放 mod-tools 下，不污染 mod 目录。
  return QCoreApplication::applicationDirPath() +
         QStringLiteral("/mod-tools/nsc-mo2/backup/mod_layout");
}

bool NscInstaller::unpackMod(const QString& archiveName, const QString& modDir)
{
  // 1) 解最外层归档到 mod 根（.nsc/.ensc/.zip/... 本身就是容器）。
  QString err;
  if (!nsc::Archive::extract(archiveName, modDir, nullptr, &err)) {
    logLine(QStringLiteral("unpack: extract failed: %1").arg(err));
    return false;
  }

  // 2) 循环展开嵌套归档（zip 里再套 .nsc）。
  const QString backup = layoutBackupRoot();
  const QStringList nested = nsc::Prepare::expandNested(modDir, backup);
  for (const QString& n : nested) {
    logLine(QStringLiteral("  unpack: nested ") + n);
  }

  // 3) 布局归一化（重名目录折叠 / 包壳上移 / 散文件归位）。
  const QStringList acts = nsc::Layout::normalizeOne(modDir, backup);
  for (const QString& a : acts.mid(0, 12)) {
    logLine(QStringLiteral("  layout: ") + a);
  }

  // 3.5) VFS 成品化：展平 Resources/Files/data 链，解密加密 NUCC。
  preparePayload(modDir, QStringLiteral("unpack"));

  // 4) 写元数据：区分 add 角色（需要 CPK 编译）与散铺/替换模组。
  const QString kind = classifyInstalledMod(modDir);
  const QString metaPath = modDir + QStringLiteral("/nsc_mod.json");
  QFile f(metaPath);
  if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
    const QByteArray json =
        "{\n  \"kind\": \"" + (kind == QLatin1String("add_cpk") ? QByteArray("add") : kind.toUtf8()) +
        "\",\n  \"name\": \"" + QFileInfo(modDir).fileName().toUtf8() +
        "\",\n  \"version\": \"\",\n  \"needsCpk\": " +
        (kind == QLatin1String("add_cpk") ? "true" : "false") +
        ",\n  \"globalOverrides\": false\n}\n";
    f.write(json);
    f.close();
  }
  logLine(QStringLiteral("unpack OK [%1]: %2").arg(kind, archiveName));
  return true;
}
