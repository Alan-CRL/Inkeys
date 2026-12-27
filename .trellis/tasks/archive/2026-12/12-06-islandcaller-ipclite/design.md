# 技术设计

## 边界与兼容

- 移除 IslandCaller 1 的组件注册、设置开关、配置字段、动作、独占资源及翻译引用；更新受影响的已有断言，不清理无关代码或历史任务记录。
- IslandCaller 2 的现有配置键与组件稳定 ID 保留，避免用户已启用状态丢失；面向用户统一显示 IslandCaller IpcLite。内部动作改为清晰的 IpcLite 命名，不保留 URL 调用别名。
- SecRandom 的 URL JSON 封装、换行定界、success 响应解析、5000ms 整体超时和退出取消语义保持不变。

## 通用命名管道模块

- 从 Helper.SecRandom.cppm 与 SecRandom.PipeIo.h 提取通用连接、句柄 RAII、可取消 overlapped I/O、完整写入及响应读取能力。通用层不得依赖 SecRandom、IslandCaller、日志或 IdtMain.h。
- 复用现有固定容量 I/O 登记和取消隔离机制：内核未完成的操作仍持有 OVERLAPPED、缓冲区与句柄；不得取消后立即释放或无界积累在途请求。
- 协议层保留各自的消息策略：SecRandom 读取一行并解析；IslandCaller 一次写入完整短 JSON，随后分块读取并丢弃，直至 EOF。不累积 IslandCaller 响应，不调用 JSON 解析器。
- 统一连接错误通过 Win32 错误值向协议适配层返回；SecRandom 保留自身诊断，IslandCaller 静默忽略。
- 通用能力只按两个现有消费者需要设计，不引入传输插件、通用 RPC 框架或新依赖。

## IslandCaller 协议

固定请求（无 BOM，无换行定界，不分拆为多条管道消息）：

```json
{"jsonrpc":"2.0","version":"1.0","method":"getRandomStudent","params":{"clientName":"AlanCRL.Inkeys3","count":1,"gender":"all","notify":true},"id":1}
```

- 管道为 `\\.\pipe\IslandCaller.Lite`。
- 连接预算独立设为 100ms；不沿用 SecRandom 的 5000ms 连接预算。
- 响应读取遵循文档，以服务端关闭连接为完成条件；不检查 result、error、id 或 JSON 合法性。
- 响应等待可由退出 stop_token 取消，不将 100ms 误用为服务端处理超时。连接后等待响应不另设任意业务超时。
- 使用有生命周期管理的后台 jthread，不在主栏交互线程等待 IPC；同一功能已有请求时忽略重复点击，避免线程/连接堆积。
- 请求启动、线程创建和请求执行的异常均在边界捕获；协议错误、连接失败、写失败、读失败均静默返回。
- ShutdownComponentActions 先阻止新请求，向在途请求发出取消，再在状态锁外 join；不得持锁等待 I/O。

## 验证范围

用户明确本地没有 C++ 工具链，只执行静态验证：项目 XML、模块/头文件登记、配置和组件引用一致性、翻译源及生成产物检查、协议请求与 Schema 对照、完整错误/取消路径人工审查。无法证明 Windows 命名管道实际时序、线程运行或界面呈现；交付时明确这些限制。
