# 云栈 · wiliwili 全屏播放器 0.4.4-ui.1

独立的 Switch OpenGL NRO。将 ZIP 内的 `switch/QuarkDriveNX-WiliPlayer/` 放入 SD 卡即可从 hbmenu 打开，不覆盖已有版本。建议通过游戏按住 R 进入完整内存模式的 hbmenu。

- 选择「在线播放」立即全屏；准备阶段显示片名和「加载中」，不在网盘列表叠弹窗。返回或取消仍回到原目录。
- 播放页按 wiliwili v1.6.0 的视频布局移植：标题、齿轮、底部渐变、播放/暂停、进度条及电视滑块、锁定、侧栏设置、底部选项页和播放诊断。白天/夜间面板跟随主机当期主题或应用内指定主题。
- 手柄：A 播放/暂停或确认当前焦点，方向键切换焦点，L/R 快退/快进，Y 显示/隐藏控制条，+ 画质，− 诊断，X 切换全屏，B 关闭面板或返回目录。触屏可点击按钮或拖进度条；只在松手时提交跳转。选到进度条时也可按 A、方向键、A 精调。
- 画质来自当前文件和账号的实际授权结果。字幕和音轨只列媒体内已有的轨道；播放列表显示当前目录页的同类媒体。投屏、弹幕和实时观看人数是 B 站专属功能，不在夸克播放器中显示。
- 沿用 0.4.4-wili.1 的 wiliwili OpenGL/MPVCore、授权取流、解码和缓存默认值，不依赖电脑桥接。原画、云端画质、预览和下载保留。播放诊断不显示签名地址或认证信息。

## 源码

播放界面参照 wiliwili `88e5876bea9502d06f46a8656e3530684d3aaf7d` 的 `video_view.xml`、`player_setting.xml`、`grid_dropdown.xml`、`video_profile.xml` 和 `VideoProgressSlider`。播放器图标为该提交的原始 SVG，实际渲染由 Borealis 的 NanoVG 完成。GPL-3.0 许可证与包内源码对应。可用 `tools/import_wili_osd.py` 从本地上游 checkout 重新生成内嵌纹理。

构建开关：在 wiliwili OpenGL 依赖已配置的 Borealis CMake 中开启 `-DQDNX_WILI_OSD=ON`，构建 `qdnx_borealis_wili_player_nro`。
