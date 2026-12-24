# QuickFrame

Windows 10/11 x64 的便携截图和贴图工具。双击 `QuickFrame.exe` 后从系统托盘进入。截图、标注、贴图、GIF 录制、OCR 和扫码均免费开放。

从 [GitHub Releases](https://github.com/CorN0r/QuickFrame/releases/latest) 下载 Windows x64 ZIP 包，解压即可运行。更新前请先从托盘退出旧版。

| 操作 | 默认快捷键 |
|---|---|
| 打开截图工作台 | F1 |
| 截图后复制、保存、贴到屏幕 | Enter、Ctrl+S、Ctrl+T |
| 贴出剪贴板里的文字、图像或文件，或恢复最近关闭的贴图 | F3 |
| 隐藏或显示当前组的贴图 | Shift+F3 |
| 切换鼠标穿透，或恢复贴图可点击 | Ctrl+Shift+F3 |
| 在截图中回放上一条或下一条记录 | 逗号、句号 |
| 在截图中显示放大镜、复制颜色 | Alt、C |

截图时将鼠标停在窗口内片刻，QuickFrame 会尝试识别鼠标下方的面板、列表项和按钮。指向导航项的文字或图标时会选中该项。指向同一行远离内容的留白时，如果能识别所属的一组导航或侧栏面板，会优先框住这个外层区域。单击选中高亮区域，滚轮向下可扩大到外层区域，向上可缩小到内层控件。按 Tab 可切换整窗与控件识别。应用未提供内部区域信息时，可以拖动框选。

拖动选区边缘的八个手柄可微调范围。主工具条最左边的指针用于选择和移动标注，扫描框用于提取选区里的文字。识别结果可以直接编辑，再点「复制文字」。点击「…」可找到扫码、局部放大、选区和导出选项。按住 Shift 点击保存图标可快速保存。

选中标注工具后，下方会显示它的快捷选项。形状和箭头可切换变体，线宽和颜色可直接调整。马赛克默认使用 16 像素的块，最大可调至 96 像素。点带圆圈的「1」，再依次点击截图，就会加上连续的编号。默认编号直径为 42 像素。橡皮擦可点删单个标注，也可框选删除多项，按一次撤销可恢复整次框删。

按空格显示或隐藏工具条，按 Esc 退出。Ctrl+Z 撤销，Ctrl+Y 重做。选中工具后，滚轮用于改线宽。在选区内右键可回到选择工具。选中已画标注后，拖动可移动，按住 Ctrl 拖动可复制，按住 Shift 拖动可旋转，按住 Alt 拖动可缩放。

点击「文字」图标，再点选区开始输入。编辑框默认透出截图画面。拖动框线可移动正在编辑或已选中的文本框。框内用来放置光标和选择文字。拖动上方的弧形箭头可旋转文字，点击右上角的叉可取消本次编辑。其余三个角、Ctrl 滚轮和字号滑杆都能调字号。工具条上的撤销按钮在文字框刚放下时就可使用。文字还支持字体、粗体、斜体、描边和可选底色。Enter 换行，Ctrl+Enter 或单击编辑框外完成，Esc 取消本次编辑。使用选择工具双击文字可再次编辑。

![QuickFrame 的文字编辑把手](docs/QuickFrame-toolbar.png)

![QuickFrame 的文字识别结果窗](docs/QuickFrame-OCR.png)

## GIF 录制

按 F1 框选后，点击工具条上位于「保存」和「复制」之间的红点图标，立即开始录制。红框标出录制范围，选区旁的工具条显示计时，以及「停止并保存」「停止并复制」和叉号。

点击带红色方块的保存图标，停止录制并直接选择保存位置。点击带红色方块的复制图标，停止录制并复制完整 GIF，可在支持文件粘贴的应用中使用。点击叉号丢弃本次录制。取消文件选择或复制失败时，成品保留在 QuickFrame 数据文件夹的 `Recordings` 目录。

![QuickFrame 的 GIF 录制和输出工具条](docs/QuickFrame-GIF-controls.png)

GIF 默认每秒采集 10 帧，可在「设置 → 截图 → GIF 录制帧率」切换到 15 FPS。画面静止时合并相同的帧。选区长边超过 1600 像素时等比缩小。保存的 GIF 会循环播放。

## 贴图

复制文字、图像或文件后，按 F3 贴到屏幕。文字保留换行，右键可「复制原始文本」。双击可收起贴图。当前剪贴板已贴过或为空时，F3 会优先恢复最近收起的贴图。托盘的「新贴图」可再次贴出当前剪贴板内容。

文字贴图按所在屏幕的缩放绘制。默认字号为 16 像素，在 200% 缩放下按 32 像素绘制。可在「设置 → 贴图」调整新贴图的字号和底色，底色可选浅色、深色或跟随界面。长行会自动换行，选中时显示淡蓝细边。图片贴图选中时显示蓝色光晕，未选中时显示白色边缘。

![QuickFrame 的文字贴图](docs/QuickFrame-text-pin.png)

贴图可直接拖动。滚轮缩放，Ctrl+滚轮调透明度，中键重置，右键可管理裁剪、背景、置顶和分组。

![QuickFrame 贴图选中和未选中状态](docs/QuickFrame-pin-edges.png)

## 设置与数据

右键单击任务栏右下角的 QuickFrame 图标，在「托盘图标」中选择「琥珀图钉」或「简笔图钉」。切换立即生效，重启后保留选择。

![两款 QuickFrame 图标在深色和浅色背景上的效果](docs/QuickFrame-icons.png)

右键托盘图标，选择「设置」。常规、截图、贴图、快捷键和高级各有独立页面。QuickFrame 默认使用瓷白主题，可在「常规 → 界面外观」选择跟随系统或石墨深色。点击快捷键框后按下组合键，点击「清除」可停用该项。用「浏览」选择快存目录或外部程序，点击「保存设置」应用修改。

![QuickFrame 设置窗口](docs/QuickFrame-settings.png)

默认数据目录为 `%LOCALAPPDATA%\QuickFrame`，快速保存进入图片目录下的 `QuickFrame`。命令行可用 `--data PATH` 指定一个独立的数据目录。历史和贴图状态保存在本机。

OCR 会自动优先调用 `OCR` 目录下的离线高精度引擎 `RapidOCR-json.exe`（支持 PP-OCRv4，常驻管道热识别、空闲自动回收），未安装时回退到 Windows 本机识别器。也可在「高级」中手动指定 `RapidOCR-json`、`PaddleOCR-json` 或 `Tesseract` 可执行文件与语言，或开启从链接获取图片。

## 命令行

```powershell
# 单次截图并在文件写入后退出
.\QuickFrame.exe --once snip --area 30 40 640 360 -o .\capture.png

# 常驻进程运行时，提取文件中的文字并等待结果
.\QuickFrame.exe ocr .\sample.png --result .\sample.txt --block 10

# 打开贴图
.\QuickFrame.exe paste --files .\capture.png --pos 100 120
```

截图命令支持 `--full`、`--active-screen`、`--active-window`、`--last`、`--delay` 和 `--hold`。输出可以是剪贴板、贴图、快速保存目录、OCR 结果或路径。使用 `--help` 查看命令。

## 构建与验证

使用带 C++ 桌面开发组件的 Visual Studio Build Tools 和 Windows SDK。在项目根目录运行 `.\build.ps1`，生成 `dist\QuickFrame.exe`。PowerShell 7 可运行 `.\tests\smoke.ps1` 验证。命令行脚本的 `-Executable` 参数可指向已解压的单文件程序。

运行 `.\build.ps1 -VerifyCaptureUi` 可验证控件悬停选区、图形设置、旧配置兼容、标注快捷选项、贴图光晕、PNG 导出及 GIF 录制。脚本会生成界面预览和 [GIF 录制样例](docs/QuickFrame-GIF-demo.gif)。

## 发布版本

将 `v1.2.3` 形式的 Git 标签推送到 GitHub 后，[Windows portable release](https://github.com/CorN0r/QuickFrame/actions/workflows/release.yml) 会按标签版本构建 Windows x64 便携包，解压核对发行文件，验证程序版本和二维码、条码识别，并在 GitHub Releases 上传 ZIP 和 SHA-256 校验文件。`v1.2.3-rc.1` 形式的标签会发布为预发行版本。

在 Actions 页面手动运行该工作流可以验证构建并下载产物。也可以在 Windows 本地运行 `.\release.ps1 -Tag v1.2.3`，在 `dist\release` 中获得同样格式的 ZIP 和校验文件。桌面交互回归可用上面的 `-VerifyCaptureUi` 单独运行。

## 许可证

QuickFrame 源码采用 [MIT 许可证](LICENSE)。版本变更见 [更新日志](CHANGELOG.md)。
