# vesta-zh-cn — VESTA 3.5.8 无损中文汉化与实时切换插件

为 Windows 64 位 **VESTA ver. 3.5.8**（JP-Minerals）设计的无损外挂式中文汉化插件。

## 特性

- **零修改原版程序**：通过 `MSIMG32.dll` 代理 + IAT Hook 在运行时动态汉化，`VESTA.exe` 保持原封不动。
- **内置一键切换按钮**：在 VESTA 顶部菜单栏最右侧追加 **`[切换英文]` / `[一键汉化]`** 按钮，点击即可**实时无重启**切换中/英文界面。
- **智能中英对照**：
  - 宽敞区域（下拉菜单项、弹窗标题、提示气泡）：显示 **`中文 (English)`**，方便对照英文教程与论文。
  - 窄控件区域（顶部菜单栏、侧边栏标签/按钮/复选框、状态栏、列表列头）：显示简洁中文，防止截断。
  - 元素符号、空间群符号（如 `Fm-3m`）、坐标数值、文件路径及输入框内容保持原样不翻译。
- **记住语言偏好**：首次启动默认开启汉化，之后自动记住上次退出前的选择（保存在 `vesta_i18n.ini`）。
- **零额外依赖**：静态链接编译，仅依赖 Windows 系统自带 DLL。

## 目录结构

- `src/` — C++ 代理 DLL、JSON 解析与翻译引擎、Win32 IAT Hook 实现
- `data/vesta_zh_cn.json` — 外置可编辑 UTF-8 中英对照词典
- `tools/extract_strings.py` — 从 `VESTA.exe` 提取界面字符串的辅助脚本
- `tools/verify_live.ps1` — PowerShell 7 实机自动化验收与截图脚本
- `scripts/build.sh` — WSL2 调用 MSYS2 UCRT64 `g++` 编译脚本
- `scripts/install.ps1` / `install.bat` — 一键安装脚本（PowerShell 7）
- `scripts/uninstall.ps1` / `uninstall.bat` — 一键彻底卸载脚本（PowerShell 7）

## 安装与卸载

> 确保安装/卸载前已关闭 VESTA。

- **安装**：双击 `scripts/install.bat`，或在 PowerShell 7 中运行：
  ```powershell
  pwsh -File scripts/install.ps1 -VestaDir "C:\Users\ThinkPad\Apps\VESTA\VESTA-win64"
  ```
- **卸载**：双击 `scripts/uninstall.bat`，或在 PowerShell 7 中运行：
  ```powershell
  pwsh -File scripts/uninstall.ps1 -VestaDir "C:\Users\ThinkPad\Apps\VESTA\VESTA-win64"
  ```

## 自定义词典

直接用 UTF-8 编辑器修改 VESTA 目录下的 `vesta_zh_cn.json`，重启 VESTA 即可生效：

- 普通词条：`"Unit Cell": "晶胞"`（宽敞区域自动显示为 `晶胞 (Unit Cell)`，窄控件显示 `晶胞`）
- 精确控制：`"Key": { "zh": "简洁中文", "bi": "自定义双语", "no_bi": true }`

## 收集未翻译词条（可选）

将 `vesta_i18n.ini` 中的 `LogUntranslated=0` 改为 `LogUntranslated=1`，打开相应对话框或菜单后，未匹配的英文词条会记录到 `vesta_untranslated.log`。

## 从源码编译

需要 WSL2 环境与 Windows 侧 MSYS2 UCRT64 工具链（`C:\msys64\ucrt64\bin\g++.exe`）：

```bash
./scripts/build.sh
```
