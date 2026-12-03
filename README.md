# PackOut 2.0.2

把一个文件夹的内容提升到上一级目录，不拆散内部的子文件夹，也不解压压缩包。

- **AutoDel**：移动内容，成功后删除空源文件夹。
- **Copy**：复制内容，保留源文件夹。

`PackOut2.cpp` 是 C++17 单文件程序，使用 Windows Shell `IFileOperation` 的进度、冲突及错误处理界面，支持 Unicode 路径，无第三方依赖，也不生成 BAT。原版 `PackOut.cpp` 和 v1.0 Release 保留。

## 使用

双击 EXE 进入 VeryLow 风格数字菜单；选择「设置」即可为所有用户安装或卸载右键菜单（HKLM，必要时弹出 UAC 提权）。也可以在终端中使用：

```cmd
PackOut2-x64.exe --autodel "D:\Downloads\Package"
PackOut2-x64.exe --copy "D:\Downloads\Package"
PackOut2-x64.exe --install
PackOut2-x64.exe --uninstall
```

资源管理器右键文件夹直接显示 `PackOut - AutoDel 自动删除原文件夹` 和 `PackOut - Copy 仅复制`，不再使用二级菜单。升级后重新安装右键菜单，会移除旧版的本机及当前用户 PackOut 菜单；其他用户以前单独注册的 HKCU 菜单需由该用户清理。普通文件操作不主动提权。请将 EXE 放在所有需要使用的用户均可访问的固定位置。正常执行不弹出 PackOut 确认，完成后自动退出；文件冲突交给 Windows Shell。部分失败时显示 `SUCCESS` / `FAILED` 和「打开文件夹」。

## 操作规则

只枚举源目录的**直接子项**，子目录由 Shell 处理。如果同名文件或文件夹已存在，按系统冲突窗口的选择执行。

AutoDel 只使用 `RemoveDirectoryW` 删除空源目录，不会递归删除剩余数据。跳过、取消或发生错误时，剩余内容保留；已移动的文件不自动回滚。

`SUCCESS` / `FAILED` 按直接子项计数，嵌套目录作为一个项目。根目录、源目录自身是重解析点、会将子项移到源目录自身的情况不处理。

## 构建

GitHub Actions 使用 MSVC 编译 x64 和 x86，Artifacts 保留 3 天。手动编译：

```cmd
cl /nologo /std:c++17 /EHsc /W4 /utf-8 /O2 /MT PackOut2.cpp /Fe:PackOut2.exe /link /SUBSYSTEM:WINDOWS /MANIFEST:EMBED
```

2.0.1 修复 Common Controls 序数 345 导致的启动失败，任务对话框改为运行时加载，无法加载时使用 MessageBox。构建检查嵌入的 v6 清单及静态导入表。

Windows 7 的兼容性需在对应系统中验证。实机文件操作测试优先使用临时目录。
