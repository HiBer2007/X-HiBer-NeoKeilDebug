# 在 AI 客户端里使用 MCP

`neokeil-debug` 提供两种 MCP 传输：

- **stdio**：`neokeil-debug.exe --mcp-stdio --elf ... --gdb ... --mode ...`
  （stdout 为纯 JSON-RPC，ready 行输出到 stderr）
- **HTTP**：`neokeil-debug.exe --elf ...` 启动后 `POST http://127.0.0.1:7890/mcp`

## Claude Code / Claude Desktop

```json
{
  "mcpServers": {
    "neokeil": {
      "command": "K:/Hardware/X-HiBer-NeoKeilDebug/build/neokeil-debug.exe",
      "args": [
        "--mcp-stdio",
        "--elf", "K:/Hardware/balance_robot/build/Debug/standard_robot.elf",
        "--gdb", "arm-none-eabi-gdb",
        "--mode", "openocd"
      ]
    }
  }
}
```

## VS Code + Copilot / Cline / Cursor（HTTP 方式）

先手动启动后端（或用 NeoKeil 扩展启动），再把 MCP 服务器指向：

```
http://127.0.0.1:7890/mcp
```

## 常用工具调用示例

```
debug_instances { "filter": "chassis_.*" }
debug_var       { "expr": "chassis_balance", "depth": 2 }
debug_eval      { "expr": "chassis_balance.pitch" }
debug_break_insert { "location": "chassis_balance_update" }
debug_run       {}
debug_memory    { "addr": "0x20000000", "len": 64 }
debug_registers {}
```

## 建议的工作流

1. `debug_instances` 找到对象（结构体/类实例）；
2. `debug_var` 读取当前值并展开成员；
3. 设断点 → `debug_run` → `debug_var` 观察；
4. 调参后用 `debug_eval` 写回（例如 `(float)chassis_balance.rate_pid.Kp = 20.0f`），
   配合波形工具验证响应。
