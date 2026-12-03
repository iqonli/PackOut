# PackOut 2.2.1

三种文件夹右键操作，单 EXE，支持 x64 / x86。原版 PackOut.cpp 保留。

- AutoDel：移动第一层内容，保留内部层级；确认成功的源文件删除，未确认的保留，只有空文件夹才删除。
- Copy：复制第一层内容，保留内部层级及源文件夹。
- TakeOut：递归提取全部文件到同级新文件夹，源文件不变。支持合并多个源目录、三种命名规则及可选内容去重。

双击打开控制台菜单，成功输入后清屏；在设置中安装或卸载三个 HKLM 右键项。使用 COM LocalServer / IExecuteCommand / IObjectWithSelection / Player，一次取得 Explorer 的全部选中项；不设程序数量上限。安装需要管理员权限，执行文件操作不主动提权。EXE 须放在所有用户可访问的固定位置。Windows 11 传统菜单可见性由系统控制。

## 命令行

    PackOut2.exe --autodel "D:\A"
    PackOut2.exe --copy "D:\A" "D:\B"
    PackOut2.exe --batch-autodel "D:\A" "D:\B"
    PackOut2.exe --batch-copy --list="D:\folders.txt"
    PackOut2.exe --takeout "D:\A"
    PackOut2.exe --batch-takeout "D:\A" "D:\B"
    PackOut2.exe --install
    PackOut2.exe --uninstall

--list= 读取 UTF-8（允许 BOM）文本，每行一个目录。多个目录按传入顺序处理。命令行可选预设：--conflict=replace|rename|dedup|skip，--folder-conflict=merge|rename|skip；TakeOut --name=original|shallow|path、--pattern=、--separator=、--merge、--dedup。提供任意 TakeOut 命名预设时跳过设置窗口。--report= 写 UTF-8 报告并不等待最终报告窗口，适合自动化；退出码 0 成功、1 失败、2 取消或参数错误。

## PackIn（撤销操作）

主菜单 4 或 `--undo` / `--packin` 打开历史树，按时间倒序，可按批次或原文件夹勾选。AutoDel 写入 `%LOCALAPPDATA%\PackOut\history.log`（UTF-8，Unix 毫秒时间戳）。只撤销 SUCCESS，验证 XXH3-128（内容变化时可选择强制继续或跳过）后复制到原父目录下的 `原名 (PackIn)`，冲突时追加 ` (1)`。保留原相对路径及文件名，不覆盖任何文件。部分失败保留记录及既定恢复目录；仅将完全恢复且无其他失败项的文件夹记录从批次中移除。失败、跳过及状态不明的记录保留至手动清除。历史树按勾选的一级或二级目录单独清除，弹窗为“清除历史”及“CHECK”，不会操作任何文件。全部记录移除后删除日志。无法确认的中断事务保留，不自动执行。原先被替换的目标文件及 DUPLICATE 不可恢复。新版历史快照记录所有可读取原文件的大小和 XXH3-128、原始目录（包括空目录）。PackIn 完成后比对文件名、目录层级、大小、内容哈希；只有一致才显示恭喜并允许删除 PackOut 结果文件、清理已记录的新增空目录，并恢复原目录名称。无法核验的旧日志、额外数据流或内容变更不提示完全一致。清理时再次逐字节比较，保留其他历史仍需要的文件。若用户选择删除 PackOut 文件而清理未完全成功，逐文件记账并保留日志供重试；不重复弹出删除确认；目录重命名失败保留历史供重试。PackIn 窗口自动检测并刷新外部 AutoDel 写入的历史，空闲时不占用日志互斥锁。清理时对只读或带附加数据流的 PackOut 文件，在确认数据内容逐字节一致后尝试删除；无法删除的文件保留并在报告左下角提供“手动删除”，调用资源管理器选中所有尚存文件。日志不保存文件内容；同盘移动也需读取内容以计算哈希。

设置 3 默认关闭：沿唯一子目录递归到第一个包含多个项目的目录（没有分叉时到最深层），输出仍位于原选中目录的父目录。AutoDel 全部成功时清除原包装目录，失败时保留原有层级；PackIn 恢复完整原结构。CLI 支持 `--recursive-target` / `--no-recursive-target` 单次覆盖设置。Explorer 右键操作成功后尝试选中结果项目。

## 文件规则

含隐藏及系统属性文件。不跟随重解析点，不拆开压缩包。AutoDel/Copy 同名冲突采用自制命令链接弹窗，支持对所有当前项目执行此操作。重名保留副本追加 (n)。相同文件比较先检查字节数，再计算 XXH3-128；AutoDel 删除重复源文件之前还需逐字节确认，存在附加数据流或无法确定时保留或重命名。普通复制使用 CopyFileExW 写入独占命名的临时文件，成功后提交；取消时清理未完成的临时文件。源目录重叠时跳过重复子任务，目标不得位于选中的源目录中。

TakeOut 采用 StrCmpLogicalW 自然名称排序，先文件后目录。原名冲突按模板重命名及全路径模式为 DFS，较深层冲突使用相对路径模式为 BFS。模板 %filename% 不含扩展名，%index% 从 1 起，%index00%、%index000% 等指定最小位数。路径分隔符默认下划线。压平重名追加 (n)，过长截断并警告。合并目录名为 A and n folders (TakeOut)，n 是其余目录数，独立目录名 A (TakeOut)。存在同名目录则追加 (n)。合并去重作用域为共同输出目录，分别处理时每个输出目录独立。

进度统一按逻辑字节数显示（B/KiB/MiB/GiB/TiB），已完成移动、跳过及失败计入已处理进度；取消停止后续任务。报告分别统计 SUCCESS、FAILED、DUPLICATE、SKIPPED、WARNING。成功且无警告自动关闭，其他情况保留报告。文件错误不会中断后续任务。

## 分发

正式 Release 和 Perry 均直接提供 `PackOut2-x64.exe` 与 `PackOut2-x86.exe`，不额外包装 ZIP。GitHub Actions 的原始 artifact 下载格式不受此约定影响。

## 构建

MSVC C++17，/MT，内嵌 Common Controls v6 清单，动态调用 TaskDialog，保留 2.0.1 序数 345 启动兼容处理。xxHash 0.8.3（BSD-2-Clause，third_party/xxhash.h 内含许可证）静态编译，无第三方运行时依赖。Windows 7 及 Windows 10 实机兼容性仍需实际验证。

    cl /nologo /std:c++17 /EHsc /W4 /utf-8 /O2 /MT PackOut2.cpp /Fe:PackOut2.exe /link /SUBSYSTEM:WINDOWS /MANIFEST:EMBED
