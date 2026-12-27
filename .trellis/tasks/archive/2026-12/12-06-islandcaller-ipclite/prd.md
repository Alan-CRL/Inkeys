# 接入 IslandCaller IpcLite 并抽取通用命名管道

## Goal

移除 IslandCaller 1 组件，将 IslandCaller 2 URL 调用迁移至 IpcLite，抽取 SecRandom 与 IslandCaller 共用的命名管道传输；仅做静态检查。

## Requirements

- 移除主栏 IslandCaller 1 抽取组件及其直接相关配置、动作、文案和断言。
- 将 IslandCaller 2 URL 功能改为 IslandCaller IpcLite，按指定文档使用 IPC，不再调用 classisland://plugins/islandcaller/call。
- 请求参数为 count=1、gender="all"、clientName="AlanCRL.Inkeys3"、notify=true；字段大小写按协议文档。
- 写入 JSON 后等待响应；收到响应后直接返回，不解析响应体，包括服务端错误响应。
- 连接超时为 100ms；所有错误忽略，不能使主程序崩溃。
- 从 SecRandom 中抽取通用命名管道模块，供 SecRandom IPC 和 IslandCaller IPC 共用；保留 SecRandom 现有行为。
- 使用现代 C++；本地没有 C++ 工具链，仅执行静态检查。

## Acceptance Criteria

- [x] 主栏与设置不再暴露 IslandCaller 1，直接相关旧实现已删除。
- [x] IslandCaller IpcLite 文案、调用和四个请求参数一致。
- [x] 请求遵循 IpcLite 的管道名称、编码、消息定界与响应完成条件。
- [x] 静态确认连接预算为 100ms，响应不解析，协议适配和后台入口捕获异常；运行时错误与退出时序未验证。
- [x] 两种 IPC 共用通用管道模块，SecRandom 协议行为静态检查保持不变。
- [x] 项目 XML/登记、配置和组件引用、20 种语言文案及既有断言完成同步；i18n check 与静态合同检查通过。未执行编译、管道运行和 UI 呈现验证。

## Notes

- 2026-12-06 重新拉取后已读取 D:/Dev/IslandCaller/docs/IpcLiteDocs/{README.md,RequestSchema.json,ResponseSchema.json}，原文档路径阻塞解除。
- 协议：IslandCaller.Lite，UTF-8 JSON 单条消息；jsonrpc="2.0"、version="1.0"、method="getRandomStudent"、id=1；读取至 EOF，不解析响应。
- 当前产品源码实际旧 URI 为 classisland://plugins/IslandCaller/Run 和 classisland://plugins/IslandCaller/Simple/1；均属于本次替换范围。
- 已定位实现边界：Business/ComponentActions、Helper/Helper.SecRandom.cppm、Helper/SecRandom.PipeIo.h、Other/Other.Config.cppm、UI/Bar、UI/Setting、i18n 和 vcxproj。
- 设计已获用户批准并完成实现；本地只做静态检查，不声明已通过编译、管道运行或界面验证。
