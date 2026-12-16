#pragma once

#include <QByteArray>
#include <QDialog>
#include <QList>
#include <QListWidget>
#include <QVector>
#include <QSize>
#include <QString>
#include <QMap>
#include <QPixmap>
#include <QPoint>
#include <QSet>

#include "nsc_roster.h"
#include "nsc_icon_source.h"

class QDragEnterEvent;
class QDragMoveEvent;
class QDropEvent;
class QMimeData;
class QMouseEvent;
class QPaintEvent;
class QSpinBox;

namespace nsc {

/// MIME：占位忍者索引（角色整体：一组 CSP_code 共占一格）
static const char* kRosterCharMime = "application/x-nsc-roster-char";
/// MIME：占位时装索引（该角色的第 n 套服装，单独塞进时装列表）
static const char* kRosterCostumeMime = "application/x-nsc-roster-costume";

/// 一个可拖拽的「角色」= 一个注册 ini 里的全部 CSP_code（同一个角色，
/// 多套服装共享一个 page/slot）。玖辛奈 kush00~03 即一组。
struct RosterChar {
  QString iniPath;
  QString modDir;
  QList<QByteArray> codes;  ///< 该角色的 CSP_code 列表（costume 0..n-1）
  int page = -1;
  int slot = -1;
  QString name() const
  {
    return codes.isEmpty() ? QStringLiteral("?") : QString::fromUtf8(codes.first());
  }
};

/// 头像格数据：占位忍者/占位时装也用与游戏槽位相同的绘制。
struct AvatarTile {
  QString code;
  QPixmap icon;
  int charIndex = -1;    ///< 对应 RosterChar 索引
  int costumeIndex = -1; ///< 时装序号；占位忍者为 -1
  QString badge;         ///< 右下角短标记（×N / 序号）
};

/// 头像网格基类：3 列、头像填满、底部黑条显示代码 + 短标记。
/// 与 GameSlots 共用一套尺寸/配色/绘制，拖拽时写自定义 MIME。
class AvatarGrid : public QWidget
{
  Q_OBJECT
public:
  explicit AvatarGrid(QWidget* parent = nullptr);
  QSize sizeHint() const override;
  void setTiles(const QVector<AvatarTile>& tiles);
  void setSelected(int index);
signals:
  void clicked(int index);
protected:
  void mousePressEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void paintEvent(QPaintEvent* e) override;
  virtual QMimeData* mimeDataFor(int index) const = 0;
  int tileAt(const QPoint& pos, int& index) const;
  QVector<AvatarTile> m_tiles;
private:
  QPoint m_pressPos;
  int m_pressed = -1;
  int m_selected = -1;
};

/// 占位忍者头像网格：整组 CSP_code 可拖入游戏槽位/时装列表。
class PlaceholderGrid : public AvatarGrid
{
  Q_OBJECT
public:
  explicit PlaceholderGrid(QWidget* parent = nullptr);
  void setChars(const QList<RosterChar>& chars, const QVector<QPixmap>& icons);
protected:
  QMimeData* mimeDataFor(int index) const override;
};

/// 占位时装头像网格：单个 code 可拖入时装列表。
class PlaceholderCostumeGrid : public AvatarGrid
{
  Q_OBJECT
public:
  explicit PlaceholderCostumeGrid(QWidget* parent = nullptr);
  void setCostumes(int charIndex, const QList<QByteArray>& codes,
                   const QVector<QPixmap>& icons);
protected:
  QMimeData* mimeDataFor(int index) const override;
private:
  int m_charIndex = -1;
};

/// 时装列表：可接收占位忍者/占位时装的拖入。
/// drop 时把拖来的 code 追加为当前选中格的下一套服装（max costume +1），
/// 与 NSC 管理器 LBoxSort_OnDrop 的 CharacterCostumeIconListPreview 分支一致。
class CostumeList : public QListWidget
{
  Q_OBJECT
public:
  explicit CostumeList(QWidget* parent = nullptr);
signals:
  void charDropped(int charIndex);
  void costumeDropped(int charIndex, int costumeIndex);
protected:
  void dragEnterEvent(QDragEnterEvent* e) override;
  void dragMoveEvent(QDragMoveEvent* e) override;
  void dropEvent(QDropEvent* e) override;
};

/// 左侧「游戏槽位」网格：按原版顺序显示当前页 1..24 格。
/// 每格头像填满（仿官方 64×64 Stretch=Fill），底部只显示角色码 + 格号。
/// 点击选中，双击清空该格的 ADD 分配。
class GameSlots : public QWidget
{
  Q_OBJECT
public:
  struct Cell {
    QVector<QByteArray> codes;
    QVector<QPixmap> icons;
    bool isAdd = false;
  };

  explicit GameSlots(QWidget* parent = nullptr);
  void setCells(const QVector<Cell>& cells, int page);
  QSize sizeHint() const override;
signals:
  void slotClicked(int slot);
  void slotCleared(int slot);
  void charDropped(int charIndex, int slot);
protected:
  void mousePressEvent(QMouseEvent* e) override;
  void mouseDoubleClickEvent(QMouseEvent* e) override;
  void dragEnterEvent(QDragEnterEvent* e) override;
  void dragMoveEvent(QDragMoveEvent* e) override;
  void dropEvent(QDropEvent* e) override;
  void paintEvent(QPaintEvent* e) override;
private:
  bool cellAt(const QPoint& pos, int& slot) const;
  int m_page = 0;
  QVector<Cell> m_cells;  ///< 索引 = slot（0 空置）
};

/// MO2 工具菜单角色名单编辑器：布局仿 NSC 管理器。
/// 左侧原版游戏槽位，中部该槽位的时装列表，右侧可拖入的 ADD 占位忍者
/// 与其时装；底部页码 +「还原点」「保存分配」。
class NscRosterEditor : public QDialog
{
  Q_OBJECT

public:
  explicit NscRosterEditor(const QString& basePath, const QString& profile,
                           const QString& game, QWidget* parent = nullptr);

private slots:
  void save();
  void restoreRoster();
  void onPageChanged(int page);
  void onSlotClicked(int slot);
  void onSlotCleared(int slot);
  void onPlaceholderClicked(int index);
  void onCharDropped(int charIndex, int slot);
  void onCostumeDropped(int charIndex, int costumeIndex);
  void onCharCostumeDropped(int charIndex);

private:
  void loadChars();
  void syncFullList(const RosterChar& c);
  void rebuild();
  void rebuildSlots();
  void rebuildPlaceholders();
  void showSlotCostumes(int slot);
  void showPlaceholderCostumes(int charIndex);
  int maxPage() const;
  int firstFreeSlotOnPage(int page) const;
  QPixmap iconFor(const QByteArray& code) const;
  /// 从模组资产 charicon XFBIN 提取的真实角色头像（非 mod_icon.png）。
  QPixmap iconForMod(const QString& modDir, const QByteArray& code) const;
  IconSource::IconSource* m_iconSource = nullptr;  ///< 模组真实头像提取器
  mutable QMap<QString, QPixmap> m_modIconCache;   ///< modDir|code -> 头像

  QString m_basePath;
  QString m_profile;
  QString m_game;
  QSet<QPair<int, int>> m_vanilla;
  QList<Roster::VanillaRow> m_vanillaRows;
  /// 工具链基准表整表（等价官方 CharacterFullList）：拖放后整表写回。
  QList<Roster::VanillaRow> m_fullList;
  QList<RosterChar> m_chars;
  /// 原版忍者加的时装：code base 命中原版角色，不属于「添加忍者」，不占新槽位。
  /// 直接并入对应原版格的服装列表（key = page*25+slot）。
  /// 并入原版格的原版时装：key=page*25+slot，值为 (iniPath, code列表)。
  /// save() 需把坐标写回对应 model_config.ini 的 [ModManager] 段（官方做法）。
  struct VanillaAddonGroup {
    QString iniPath;
    QList<QByteArray> codes;
  };
  QMap<int, VanillaAddonGroup> m_vanillaAddons;
  QMap<int, int> m_slotOwner;  ///< page*25+slot -> RosterChar 索引

  GameSlots* m_slots = nullptr;
  QVector<GameSlots::Cell> m_currentCells;  ///< 当前页 1..24 格的显示数据
  CostumeList* m_slotCostumes = nullptr;
  PlaceholderGrid* m_placeholders = nullptr;
  PlaceholderCostumeGrid* m_placeholderCostumes = nullptr;
  QSpinBox* m_pageSpin = nullptr;
  int m_currentPage = 0;
  int m_selectedSlot = 1;
  int m_selectedPlaceholder = -1;
};

}  // namespace nsc
