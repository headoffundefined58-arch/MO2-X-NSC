# MO2-X-NSC — NSC / NS4 插件 DLL 源码

MO2 2.5.2 的 C++ 插件源码，仅对 NSC（NARUTO X BORUTO Ultimate Ninja STORM CONNECTIONS）与 NS4（Ultimate Ninja STORM 4）游戏实例生效。

功能：
- `.nsc/.ensc/.uns/.unse/.nus4` 原生安装与布局归一化；启动前调用 `NscCompiler.exe` 编译工具链，编译失败阻止游戏启动。
- 每次刷新自动为缺失/损坏的模组补齐 `nsc_mod.json`（不覆盖已有合法描述符）。
- 替换 MO2 右侧「内容」标签页为 NSC 编辑器表单顺序的忍者头像列表，头像下方显示忍者代码；单选联动高亮、双击滚动对应位置。
- `nsc_mod.json` 同名文件冲突白名单；其他冲突标识保持 MO2 原生显示。
- 界面标签、汇总行与弹窗文案随 MO2 语言同步（中/英）。

配套：
- MO2 2.5.2 NSC/NS4 支持版（核心源码 + 游戏定义 + 编译驱动 + 发布包）：
  https://github.com/headoffundefined58-arch/modorganizer/releases/tag/v2.5.2-nsc-ns4
- NSC 管理器编辑器源码：https://github.com/headoffundefined58-arch/NSC-ModManager

CI：`.github/workflows/build.yml`（Qt 6.7.1 / MSVC，golden test 通过后将 `nsc_plugin.dll` 发布到 `ci-latest`）。

历史清理：已移除放弃的 CRE 名单编辑器（`nsc_roster.dll`）、旧工作区遮蔽/合并模块（`nsc_merge`）、已由 C++ 解包替代的 `nsc_unpack.py`，以及失效的 Python 设置项。
