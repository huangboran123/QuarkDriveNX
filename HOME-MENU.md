# 在 HOME 菜单启动云栈

这个 SD 卡包内是 **QuarkDrive NX 0.3.1 的 NRO**，不是独立的 NSP 或 XCI。若只想让 HOME 菜单出现「云栈 · QuarkDrive NX」图标，可在 Switch 本机为它安装一个转发器。转发器不包含网盘程序；点击图标时，会打开以下路径的 NRO：

```text
sdmc:/switch/QuarkDriveNX/QuarkDriveNX.nro
```

## 在 Switch 上创建入口

1. 将 ZIP 解压到 SD 卡根目录，检查 NRO 在上述位置。先通过 hbmenu 打开一次，确认应用本身能正常启动。
2. 如果你的初代 Switch 环境已经支持安装和运行自制 NSP，可从 [Sphaira 的项目发布页](https://github.com/NaGaa95/sphaira/releases)获取 Sphaira，用应用模式启动。
3. 在 Sphaira 的 **Homebrew** 列表中选中「云栈 · QuarkDrive NX」，按 **X** 打开 **Options**，选择 **Install Forwarder**，按提示确认。返回 HOME 菜单，从新图标启动。本步骤参考 [Sphaira 1.1.0 的菜单实现](https://github.com/NaGaa95/sphaira/blob/1.1.0/sphaira/source/ui/menus/homebrew.cpp)。
4. 以后更新只需替换同路径的 NRO，不需要重做入口。不要移动、重命名或删除 NRO。

仅装 Atmosphère 不代表能安装和运行这种转发器；[Atmosphère 项目不支持此类安装](https://github.com/Atmosphere-NX/Atmosphere/issues/2426)。如果主机不接受它，保留原 NRO，从 hbmenu 启动即可。此包不包含也不修改系统补丁，不需要向任何人发送主机密钥。

## 必须拿到一个单独的 NSP 文件时

如果你已经在自己的电脑上配置并授权了 [NTON](https://github.com/rlaphoenix/NTON)，可以用下面的命令本地生成转发 NSP。该工具会从 NRO 提取应用名称和图标；本包未运行这一步，也未生成或实机验证 NSP。

```powershell
nton build "E:/MyProject/SwitchHomeBrew/QuarkDriveNX/dist/QuarkDriveNX.nro" --sdmc "/switch/QuarkDriveNX/QuarkDriveNX.nro"
```

生成后也要保留 SD 卡上的 NRO。XCI 是卡带镜像格式，不用于本项目的 HOME 快捷入口。
