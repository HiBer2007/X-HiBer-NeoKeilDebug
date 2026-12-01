# 硬件实测（STM32F407ZGT6 + ST-Link V3）

2026-12-01 实测，固件见 [tests/board_f407zg](../tests/board_f407zg/)。

## 环境

| 项 | 值 |
|---|---|
| MCU | STM32F407ZGT6（device id 0x101f6413，1MB Flash） |
| 调试器 | STLINK V3J15M7B5S1（API v3），VID:PID 0483:374F |
| 目标电压 | 3.25 V |
| 固件 | 最小 F407 测试固件（HSI 16MHz，无外设） |
| GDB | arm-none-eabi-gdb 13.3.1 |
| 服务器 | xPack OpenOCD 0.12.0 / 官方 ST-LINK_gdbserver 7.14.0 |

## 结果

| 功能 | OpenOCD | 官方 ST-LINK_gdbserver |
|---|---|---|
| 连接（halt 在 Reset_Handler） | ✅ | ✅ |
| 函数断点 `demo_step` | ✅ | ✅ |
| 命中后 eval `g_counter` | ✅（0→1） | ✅（0→1） |
| 结构体 `g_demo` 成员树 | ✅ magic/pitch/kp/mode/name | ✅ |
| 类对象 `g_ctrl` 成员树 | ✅ kp/ki/kd/state/target/feedback/output | ✅ |
| 实例查询 `g_*` | ✅ 4 个全局对象 | ✅ |
| 寄存器读取（pc=0x0800024c） | ✅ | ✅ |
| 内存读取 0x20000000 | ✅ `a5a5a5a5 0000803e 0000c03f 01000000` | ✅ |
| Step Over / Step In / Step Out | ✅ | ✅ |
| 由 NeoKeil 自动拉起服务器 | ✅ 0.8 s | ✅ 0.2 s |

内存 dump 与固件初始值完全一致（magic=0xA5A5A5A5、pitch=0.25f、kp=1.5f、mode=1）。

## 实测中发现并修复

1. **Windows 动态端口排除**：4444 落在系统排除区（4411–4510），OpenOCD 默认绑定 telnet 失败；
   默认命令加 `-c "telnet_port disabled" -c "tcl_port disabled"`。
2. **连接重试无上限**：目标不可达时 `-target-select` 每次超时 2 s × 50 次，接口会卡 100 s；
   改为 10 s 总超时。
3. **C++ 成员树**：GDB 对 class/struct 插入 `public` 伪节点，原实现只显示 `public`；
   现在自动展开为真实成员。
4. **MCP stdio**：ready 行改走 stderr，保证 stdout 纯 JSON-RPC。

## 复现

```powershell
cd tests/board_f407zg
.\build.ps1
openocd -s <scripts> -f interface/stlink.cfg -f target/stm32f4x.cfg `
        -c "program build/f407zg_test.elf verify reset exit"
neokeil-debug.exe --elf build/f407zg_test.elf --gdb arm-none-eabi-gdb --mode openocd `
  --server-cmd "openocd -s <scripts> -f interface/stlink.cfg -f target/stm32f4x.cfg"
```
