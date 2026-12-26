# AI 控制、CLI 与 MCP

Fluent 串口助手提供本机控制接口，使脚本和 AI 客户端能够复用 GUI 中已经打开的串口会话、协议模板、收发记录和快速绘图窗口。

## 架构

```text
AI 客户端 ── MCP stdio ── fluentserial-mcp ─┐
                                             ├── 用户级本地 JSON IPC ── GUI 会话 ── 串口设备
脚本/终端 ───────────── fluentserial-cli ───┘                         ├── 协议解析
                                                                       └── 实时曲线
```

- GUI 是串口的唯一所有者，CLI 和 MCP 不会再次打开同一串口，因此不会与 GUI 抢占设备。
- `SessionControl` 定义会话领域能力；界面控件、IPC 和 MCP 不互相依赖。
- 本地 IPC 使用 `QLocalServer`/`QLocalSocket` 和单行 JSON，仅允许当前系统用户访问。
- CLI 和 MCP 都是薄客户端。CLI 适合人工调试、Shell 脚本和自动测试；MCP 适合支持工具调用的 AI 客户端。
- MCP 使用标准 stdio 传输，兼容协议版本 `2025-11-25`、`2025-06-18`、`2025-03-26` 和 `2024-11-05`。

使用 CLI 或 MCP 前，需要先启动 Fluent 串口助手 GUI。

## CLI

开发构建中的程序位于构建目录。安装后的位置如下：

- Windows：安装目录中的 `fluentserial-cli.exe`
- macOS：`FluentSerialAssistant.app/Contents/MacOS/fluentserial-cli`
- Linux：`fluentserial-cli`

所有正常输出和业务错误都是紧凑 JSON。成功退出码为 `0`；命令参数错误为 `2`；GUI/IPC 不可用为 `2`；GUI 返回业务错误为 `4`。

### 查询与增量读取

```bash
fluentserial-cli ping
fluentserial-cli ports
fluentserial-cli sessions
fluentserial-cli status
fluentserial-cli records --direction rx --limit 20
fluentserial-cli read-since --after 42 --direction rx --limit 200 --max-bytes 65536
fluentserial-cli protocols
fluentserial-cli protocol-values
fluentserial-cli plot-stats
```

`status` 返回单调递增的 `firstRecordId` 与 `nextRecordId`，每条记录包含稳定的 `id`。`read-since` 按 `afterRecordId` 游标和字节预算分页读取新增记录，并在缓冲区滚动淘汰导致游标前记录丢失时返回 `droppedBeforeCursor: true`。

除端口扫描、会话列表和虚拟串口故障注入外，命令默认操作 GUI 当前会话。多会话场景可显式指定：

```bash
fluentserial-cli status --session session-2
fluentserial-cli select --session session-2
```

### 连接、流控与发送

```bash
fluentserial-cli connect \
  --port cu.usbmodem13101 \
  --baud 115200 \
  --data-bits 8 \
  --parity none \
  --stop-bits 1 \
  --flow-control none

fluentserial-cli send-text --text 'read temperature' --encoding utf-8 --line-ending crlf
fluentserial-cli send-hex --hex '01 03 00 00 00 02 C4 0B'
fluentserial-cli set-lines --set-dtr true --set-rts false
fluentserial-cli set-lines --set-dtr false --pulse-ms 100
fluentserial-cli clear-records
fluentserial-cli disconnect
```

- `set-lines` 支持直接设置或按 `--pulse-ms` 毫秒脉冲翻转 DTR/RTS 并在脉冲结束后自动恢复原电平（适用于 MCU 复位或进入 Bootloader）。
- `clear-records` 清空终端、记录与字节计数，同时将 `firstRecordId` 推进到清空前的 `nextRecordId`，确保单调游标永不回退。
- HEX 发送默认逐字节发送输入内容，不会隐式应用 GUI 的“自动追加校验”设置；这保证 AI 调用的结果可预测。

### 闭环等待、宏执行与虚拟故障注入

```bash
# 等待文本、HEX、正则或协议解码字段（支持上下界与地址筛选）
fluentserial-cli wait-for --mode text --pattern 'OK' --wait-timeout 3000
fluentserial-cli wait-for --mode hex --pattern 'AA 55 01' --after 10 --wait-timeout 2000
fluentserial-cli wait-for --mode regex --pattern 'TEMP=[0-9]+\.[0-9]+' --wait-timeout 5000
fluentserial-cli wait-for --mode protocol_field --field temperature --min 20 --max 80 --wait-timeout 5000

# 执行已配置的宏命令序列并获取每步结构化结果
fluentserial-cli macro-run --loops 1

# 开启虚拟串口对并注入拆包、延时、合包与周期性位翻转故障
fluentserial-cli virtual-faults --enable-pair true --fragment-max-bytes 4 --delay-ms 10 --corrupt-every-nth 5
fluentserial-cli virtual-faults --reset
```

### 异常触发快照与 `.fsacap` 会话录包回放

```bash
# 布防异常触发器（支持 protocol_error / text / regex / hex / field_range / timeout）
fluentserial-cli trigger-arm --mode protocol_error --pre-window-ms 3000 --post-window-ms 2000 --snapshot-dir /tmp/snaps
fluentserial-cli trigger-arm --mode field_range --field temp --min 0 --max 80 --pre-window-ms 5000 --post-window-ms 1000
fluentserial-cli trigger-arm --disarm

# 查询当前触发器布防状态、命中次数、最新快照路径与历史触发事件
fluentserial-cli trigger-status

# 导出当前会话为 .fsacap 录包，或加载录包到离线时间轴回放条进行重放与离线重解析
fluentserial-cli capture-save --path /tmp/session.fsacap
fluentserial-cli capture-load --path /tmp/session.fsacap
fluentserial-cli capture-load --path /tmp/session.fsacap --paused
```

### 协议与曲线

```bash
fluentserial-cli protocol-use --name 'Example Template'
fluentserial-cli records --direction rx --limit 10
fluentserial-cli plot --plot-protocol keyValue --plot-field 'free sram' --clear
```

启用二进制协议模板后，`records` 的 RX 项会增加结构化的 `protocol` 对象，包括命令字、载荷、帧长和校验结果。

绘图解析由独立的解析层完成，界面只负责展示。文本记录会保留行边界，避免一次串口读取包含多行时把通道错位。快速绘图窗口的“解析设置”使用同一配置模型：文本/JSON 可直接筛选字段，二进制可选择完整帧或协议载荷。载荷模板已定义数据字段时直接复用模板中的类型、字节序、倍率和加值，可通过“编辑协议”修改；其他情况在解析设置中手动配置字段。界面应用的配置会持久化，之后 CLI/MCP 修改时也会同步到窗口。

- `numbers`：提取每行的全部数字。
- `delimited`：提取逗号、分号或空白分隔的纯数字。
- `keyValue`：提取 `name=value` 或 `name:value`，支持多词和 Unicode 字段名，例如 `free sram: 43815`。
- `json`：递归提取对象和数组中的数值，嵌套字段使用路径名，例如 `system.free`、`channels[0]`。
- `binary`：从完整帧或启用的协议模板载荷中提取二进制字段。

`--plot-field` 可重复指定，只保留目标字段。使用 `payload` 时，模板中已有的载荷字段优先于 `--binary-field`；模板没有定义字段时，才使用手动字段配置。两者均为空时，每个字节自动映射为 `CH1`、`CH2` 等无符号曲线。

模板字段也可直接用于 CLI 绘图：

```bash
fluentserial-cli protocol-use --name 'Example Template'
fluentserial-cli plot --plot-protocol binary --binary-source payload --clear
```

模板中的设备地址会区分同一总线上的曲线。保存同名模板的修改后，关联的曲线窗口同步字段定义并清空旧数据；修改其他模板不会覆盖当前曲线的配置。原始串口数据按模板长度字段或固定载荷长度重组；没有长度信息时，需要先在接收设置中配置断帧。断开或重新连接会丢弃尚未收齐的帧，保留已有曲线历史。

没有模板字段时，结构化二进制字段通过可重复的 JSON 参数定义：

```bash
fluentserial-cli plot \
  --plot-protocol binary \
  --binary-source payload \
  --binary-field '{"name":"temperature","byteOffset":0,"type":"i16","byteOrder":"little","scale":0.1}' \
  --binary-field '{"name":"pressure","byteOffset":2,"type":"u32","byteOrder":"big","scale":0.01,"add":-100}' \
  --clear
```

- `binarySource`/`--binary-source` 为 `frame` 或 `payload`；使用 `payload` 前必须选择并启用二进制协议模板。
- `byteOffset` 相对于所选来源从 `0` 开始。
- `type` 支持 `u8`、`i8`、`u16`、`i16`、`u32`、`i32`、`u64`、`i64`、`f32` 和 `f64`。
- `byteOrder` 支持 `little` 和 `big`；单字节字段会忽略字节序。
- 最终值按 `decoded * scale + add` 计算，`scale` 和 `add` 默认分别为 `1` 和 `0`。

### 原始动作调用

新增 IPC 动作时，可以先通过通用入口验证，无需立即增加 CLI 子命令：

```bash
fluentserial-cli call session.status --params '{"session":"session-1"}'
```

## MCP

MCP 服务程序安装位置：

- Windows：安装目录中的 `fluentserial-mcp.exe`
- macOS：`FluentSerialAssistant.app/Contents/MacOS/fluentserial-mcp`
- Linux：`fluentserial-mcp`

在支持 stdio MCP 的客户端中加入类似配置：

```json
{
  "mcpServers": {
    "fluent-serial-assistant": {
      "command": "/absolute/path/to/fluentserial-mcp"
    }
  }
}
```

MCP 服务遵循官方的 [stdio 传输](https://modelcontextprotocol.io/specification/2025-11-25/basic/transports)、[生命周期](https://modelcontextprotocol.io/specification/2025-11-25/basic/lifecycle)和[工具](https://modelcontextprotocol.io/specification/2025-11-25/server/tools)规范。标准输出只写 MCP JSON-RPC 消息，诊断信息写入标准错误。

### MCP 工具

| 工具 | 用途 |
| --- | --- |
| `session_list` | 列出 GUI 会话及其状态 |
| `session_select` | 切换当前 GUI 会话 |
| `serial_list_ports` | 扫描串口及 USB 标识 |
| `serial_get_status` | 获取连接、计数和协议状态 |
| `serial_connect` | 在目标 GUI 会话中连接串口 |
| `serial_disconnect` | 断开串口 |
| `serial_send_text` | 按指定编码发送文本 |
| `serial_send_hex` | 发送精确 HEX 字节 |
| `serial_get_records` | 获取收发记录和协议解析结果 |
| `serial_read_since` | 按单调记录游标与字节预算增量分页读取记录 |
| `serial_wait_for` | 异步等待文本、HEX、正则或协议字段（含数值范围）匹配 |
| `serial_set_lines` | 控制或按毫秒脉冲翻转 DTR/RTS 信号线 |
| `serial_clear` | 清空记录与计数并保持单调游标不回退 |
| `protocol_list` | 获取二进制协议模板 |
| `protocol_select` | 选择并启用协议模板 |
| `protocol_get_values` | 读取各设备最新协议解码字段值与有效/错误帧计数 |
| `plot_open` | 打开实时曲线，配置文本/JSON 字段筛选或二进制字段解码 |
| `plot_get_stats` | 读取各曲线通道统计信息（样本数、最新值、最小/最大/均值与峰峰值） |
| `macro_run` | 异步执行宏命令序列并返回每步通过/失败报告 |
| `virtual_set_faults` | 控制内置虚拟串口对及拆包、延时、合包、位翻转故障注入 |
| `trigger_configure` | 布防或停止异常触发器（协议校验错误、文本、正则、HEX、字段越限、接收超时），自动采集前后窗快照并冻结视图 |
| `trigger_get_status` | 查询异常触发器的布防状态、配置、命中次数、最新快照路径与事件历史 |
| `capture_save` | 将当前会话收发记录、串口配置、协议元信息与触发事件导出为 `.fsacap` 录包 |
| `capture_load` | 加载 `.fsacap` 录包到离线回放时间轴，支持瞬时重放或暂停单步回放及离线重解析 |

工具调用同时返回 MCP `content` 和 `structuredContent`，业务错误通过 `isError: true` 返回，方便模型自行修正参数。

## IPC 协议

IPC 版本为 `1`，每个连接发送一个以换行结束的 JSON 请求，并接收一个 JSON 响应。消息上限为 1 MiB。

请求示例：

```json
{"id":"request-1","version":1,"action":"session.status","params":{"session":"current"}}
```

成功响应：

```json
{"id":"request-1","ok":true,"result":{"session":"session-1","connected":false}}
```

错误响应使用稳定的错误码：

```json
{"id":"request-1","ok":false,"error":{"code":"SESSION_NOT_FOUND","message":"Session was not found: session-9"}}
```

IPC 是内部版本化接口。外部自动化优先使用 CLI 或 MCP，以便后续协议升级时保持兼容。
