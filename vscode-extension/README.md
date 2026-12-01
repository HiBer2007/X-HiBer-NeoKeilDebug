# X-HiBer NeoKeil Debug — VS Code 扩展

把 [X-HiBer NeoKeil Debug](https://github.com/HiBer2007/X-HiBer-NeoKeilDebug) 的调试面板嵌到
VS Code 侧边栏：断点、单步、监视（结构体/类展开）、寄存器、内存、调用栈、实例查询、MCP。

## 使用

1. 安装 `xh-neokeil-debug-0.1.0.vsix`（`code --install-extension ...`）；
2. 在设置里填 `xhNeoKeil.elf`、`xhNeoKeil.gdb`、`xhNeoKeil.mode`；
3. 命令面板执行 **NeoKeil: 连接目标**，面板在右侧打开；
4. 调参时：在 Instances 里搜 `chassis_.*`，点条目加入监视；Watch 里展开结构体成员。

## 设置

| 设置 | 说明 |
|---|---|
| `xhNeoKeil.elf` | ELF 路径 |
| `xhNeoKeil.gdb` | gdb 路径（默认 `arm-none-eabi-gdb`） |
| `xhNeoKeil.mode` | `attach` / `openocd` / `stlink` / `jlink` / `custom` / `local` |
| `xhNeoKeil.serverCmd` | 覆盖调试服务器命令 |
| `xhNeoKeil.target` | 例如 `extended-remote localhost:3333` |
| `xhNeoKeil.port` | HTTP 端口（0 = 自动） |
| `xhNeoKeil.backendPath` | 后端 exe 路径（默认用插件内置 `bin/`） |

## 打包

```powershell
# 在仓库根目录
cmake --build build            # 产出 build/neokeil-debug.exe
cd vscode-extension
mkdir media, bin
copy ..\src\web\* media\
copy ..\build\neokeil-debug.exe bin\
npx @vscode/vsce package --no-dependencies
```

产物 `xh-neokeil-debug-0.1.0.vsix` 可用 `code --install-extension` 或“从 VSIX 安装”加载。
