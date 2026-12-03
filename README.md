# PackOut 2.0

将指定文件夹的直接子项复制或移动到父目录。

- AutoDel：移动成功后只删除空源目录。
- Remain：复制内容并保留源目录。

`PackOut2.cpp` 为单文件 C++17 程序，使用 Windows Shell `IFileOperation` 处理文件操作与进度。原版 `PackOut.cpp` 保留。
