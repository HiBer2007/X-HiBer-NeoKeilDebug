# X-HiBer NeoKeil Debug

Keil 风格的 **GDB 调试侧栏**：C++ 后端（GDB/MI）+ 内置 Web UI + MCP 服务器。
兼容 ST-Link / J-Link / OpenOCD 等任何 GDB server，面向 STM32 等嵌入式固件调试与调参。

- **单文件可移植 EXE**：UI 资源编译进 exe，MinGW 静态链接，拷走即用；
- **两种用法**：独立网页版（`http://127.0.0.1:7890`）或 VS Code 插件内嵌面板；
- **MCP**：stdio 与 HTTP JSON-RPC 两种传输，AI 可直接读写调试目标；
- **实例查询**：按名称正则搜索全局/静态变量（结构体、类对象），点一下即加入监视；
- **结构体/类监视**：`debug_var` 展开成员树（深度可调）。

## 功能

| 区域 | 能力 |
|---|---|
| 工具栏 | Run/Continue、Pause、Reset & Halt、Step Into/Over/Out、Stop |
| 会话 | 模式：`attach` / `openocd` / `stlink` / `jlink` / `custom` / `local`；自动探测已安装的调试服务器 |
| 断点 | 按 `file:line`、函数名、`*地址` 设置；列表与删除 |
| 监视 | 任意表达式；结构体/联合/类展开成员树 |
| 寄存器 | 全寄存器读取（GDB `-data-list-register-values x`） |
| 内存 | 任意地址读取并显示 hex + ASCII |
| 调用栈 | 帧列表（函数/文件/行/地址） |
| 控制台 | GDB 原始输出流 |
| 实例 | `-symbol-info-variables --name <regex>` 快速定位已存在的对象 |
| MCP | `initialize`、`tools/list`、`tools/call`（21 个工具） |

## 构建

需要 CMake ≥ 3.22、支持 C++20 的编译器（Windows 推荐 MinGW-w64 g++）。

```powershell
cmake -S . -B build -G Ninja `
      -DCMAKE_C_COMPILER=H:/mingw64/bin/gcc.exe `
      -DCMAKE_CXX_COMPILER=H:/mingw64/bin/g++.exe `
      -DCMAKE_BUILD_TYPE=Release
cmake --build build
# 产物：build/neokeil-debug.exe（单文件，已内嵌 UI）
```

Linux/macOS 同法（去掉编译器参数），静态化参数只在 MinGW 下启用。

## 运行

```powershell
# 1) 已有 gdbserver / OpenOCD 监听 3333
neokeil-debug.exe --elf firmware.elf --gdb arm-none-eabi-gdb --mode attach

# 2) 自动拉起 OpenOCD（ST-Link / CMSIS-DAP）
neokeil-debug.exe --elf firmware.elf --gdb arm-none-eabi-gdb --mode openocd

# 3) J-Link
neokeil-debug.exe --elf firmware.elf --gdb arm-none-eabi-gdb --mode jlink

# 4) 调试本机程序（无需硬件，测试用）
neokeil-debug.exe --elf app.exe --gdb gdb --mode local --open

# 5) MCP stdio（供 VS Code / Claude 等客户端）
neokeil-debug.exe --elf firmware.elf --mcp-stdio
```

启动后第一行输出：

```json
{"ready":true,"port":7890,"url":"http://127.0.0.1:7890/","pid":0}
```

### 三种 GDB server 的典型命令

| 模式 | 默认命令 |
|---|---|
| openocd | `openocd -f interface/stlink.cfg -f target/stm32f4x.cfg` |
| jlink | `JLinkGDBServerCL -device STM32F407IG -if SWD -speed 4000 -port 2331 -noir` |
| stlink | `ST-LINK_gdbserver -p 61234`（不同版本参数不同，可用 `--server-cmd` 覆盖） |
| attach | 不加 server，连 `--target`（默认 `extended-remote localhost:3333`） |

`--server-cmd` 可完全自定义；`--target` 可写 `extended-remote <host>:<port>` 或 `remote ...`。
连接后默认发 `monitor reset halt`（`--no-reset` 关闭）。

## HTTP API

`POST /api/rpc`，请求体 `{"method":"...","params":{...}}`：

```
status start stop run pause reset step_over step_in step_out
break_insert break_delete break_list eval var registers memory
instances stack threads console servers
```

`GET /api/events` 为 SSE 状态流；`POST /mcp` 为 MCP JSON-RPC。

## MCP

stdio 或 `POST /mcp` 均可，工具：

`debug_status`、`debug_start`、`debug_stop`、`debug_run`、`debug_pause`、`debug_reset`、
`debug_step_over`、`debug_step_in`、`debug_step_out`、`debug_break_insert`、`debug_break_delete`、
`debug_break_list`、`debug_eval`、`debug_var`、`debug_registers`、`debug_memory`、
`debug_instances`、`debug_stack`、`debug_threads`、`debug_console`、`debug_servers`。

示例：

```json
{"jsonrpc":"2.0","id":1,"method":"tools/call",
 "params":{"name":"debug_var","arguments":{"expr":"chassis_balance","depth":2}}}
```

## 硬件实测

在 STM32F407ZGT6 + ST-Link V3 上验证过 OpenOCD 与官方 ST-LINK_gdbserver 两条链路
（断点、单步、结构体/类成员树、实例查询、寄存器、内存），细节见
[docs/hardware-test.md](docs/hardware-test.md)，测试固件在
[tests/board_f407zg](tests/board_f407zg/)。

## 测试

```powershell
cmake --build build
./build/test_json_mi.exe     # JSON / MI 解析
./build/test_gdb_e2e.exe     # 本机 gdb 端到端（断点/求值/单步/符号）
./build/test_exec_run.exe    # exec-run 与事件顺序
```

## 安全

服务只绑定 `127.0.0.1`，不监听外部网卡；调试器本身可执行任意目标操作，请勿在不受信任环境暴露端口。

## 许可证

本项目采用 **OH IT'S HiBer'S SHIT 私有许可证（OIHS）版本 1.2**。OIHS 是私有、源码可用的许可证，不是开源许可证，不向公众授予使用许可。

除 OIHS 1.2 明确允许的情形外，任何使用均须取得单独的书面 OIHS-UAL；商业使用须取得明确允许商业使用的 UAL。官方发布的二进制发行文件可无需 UAL 用于非商业用途。贡献受 OIHS-CLA 管辖（参见 https://github.com/HiBer2007/OIHS）。

- 英文正式文本：[LICENSE](LICENSE)
- 中文译本：[LICENSE.CN](LICENSE.CN)

SPDX-License-Identifier: LicenseRef-OIHS-1.2
