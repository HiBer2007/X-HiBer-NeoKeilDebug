# 板级测试固件（STM32F407ZGT6 + ST-Link V3）

不需要任何外设：只提供可断点、可观察的全局变量/结构体/类对象，用于验证
**GDB 调试链路**（断点、单步、表达式、结构体树、实例查询、寄存器、内存）。

## 硬件

- STM32F407ZGT6 空板（1MB Flash / 128KB RAM，HSE 不依赖：固件按 HSI 16MHz 运行）
- ST-Link V3（SWD：SWDIO=PA13、SWCLK=PA14、GND、3V3）

实测：目标电压 3.25V，OpenOCD 识别 `Cortex-M4 r0p1`，6 个硬件断点、4 个观察点。

## 构建

```powershell
.\build.ps1        # 产出 build/f407zg_test.elf / .bin / .hex
```

工具链默认 `%LOCALAPPDATA%\stm32cube\bundles\gnu-tools-for-stm32\14.3.1+st.2\bin`。

## 烧录（OpenOCD）

```powershell
openocd -s <openocd-脚本目录> -f interface/stlink.cfg -f target/stm32f4x.cfg `
        -c "program build/f407zg_test.elf verify reset exit"
```

## 用 NeoKeil 调试

```powershell
# 方式 A：OpenOCD（NeoKeil 自动拉起）
neokeil-debug.exe --elf build/f407zg_test.elf --gdb arm-none-eabi-gdb --mode openocd `
  --server-cmd "openocd -s <scripts> -f interface/stlink.cfg -f target/stm32f4x.cfg"

# 方式 B：官方 ST-LINK_gdbserver（NeoKeil 自动拉起）
neokeil-debug.exe --elf build/f407zg_test.elf --gdb arm-none-eabi-gdb --mode stlink `
  --server-cmd "C:\...\ST-LINK_gdbserver.exe -p 61234 -e -cp C:\...\programmer\2.24.0+st.1\bin"
```

预期：连接后停在 `Reset_Handler`（或 `busy_delay`），`demo_step` 断点命中，
`g_counter` 随单步递增，`g_demo`/`g_ctrl` 成员可展开。

> Windows 上 4444/6666 可能落在系统动态端口排除区（`netsh int ipv4 show excludedportrange protocol=tcp`），
> OpenOCD 默认会尝试绑定 telnet 4444 而失败；NeoKeil 的 openocd 默认命令已加
> `-c "telnet_port disabled" -c "tcl_port disabled"`。
