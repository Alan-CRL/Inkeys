# 约束草案：PptCOM 与 PPT 翻页链路的维护边界

拟作为 `.trellis/spec/ppt-interop/com-contract.md` 新增一节"维护约束"。每条都应能在审阅 diff 时直接判定是否违反。经用户确认后再落盘，并按 Codex 意见合并（见 `comparison.md`）。

## 1. 职责白名单

PptCOM 只做三件事：

1. **发现与绑定**：ROT 扫描与重绑。
2. **观察并发布纯值**：场次、页码、描述符、批注工具。
3. **执行有限命令**：翻页直连、ExitShow、ExitAnnotation、View、Activate。

不属于这三类的新功能不进 PptCOM：能在原生侧完成的放原生侧，需要新 Office 能力的等插件化后另行设计。

## 2. 线程与锁（现架构冻结）

- Office 访问只有两条路径：owner 线程，以及 Next/Previous 直连。
- 不得新增线程、计时器、后台任务、重试循环或新的邮箱命令。新命令默认走 owner 邮箱。只有"用户一次操作对应一次 Office 调用、且必须打断动画"的命令才可申请直连，须先在本规范登记。
- `rootGate` 内只允许两类操作：
  - 直连：读 root 字段、取得一个临时对象、一次调用、释放该临时对象；
  - owner：纯值提交、root 字段替换、释放旧 root。

  不得在锁内做观察、描述符读取、日志 I/O、等待或回调。锁顺序固定为 `rootGate` → 会话 gate。
- 事件回调只能推进代次、置标志、`MarkPagePending` 和唤醒，不得访问 Office，不得持有或释放事件参数。

## 3. COM 引用

- 每次取得对象值都必须在同一函数的 `finally` 里恰好释放一次，先子后父。禁止链式 dynamic；禁止把临时对象存进字段（root 安装除外）。
- 不得新增 `GC.Collect`、`FinalReleaseComObject` 或其他替代释放的做法。`FullCleanup` 末尾的 GC 是唯一既有例外，不得扩散。
- 新增 Office 调用必须注明：在哪个线程、是否持锁、失败时返回什么，并用 `PptPerfTrace` 包住，使其可计时。计时与诊断不得增加 COM 调用或引用。

## 4. 不留死结构

- 删除功能时，同步删除它的字段、参数、分支、常量、日志字段、测试 seam 和诊断开关。COM 方法签名为了 ABI 必须保留的，只在实现处注释"仅为兼容、不读取"。
- 禁止注释掉的代码块、无调用的私有方法、只写不读的字段、只为日志存在的状态位。
- 仅测试使用的入口必须标注"仅测试"，并且不得被生产路径调用。

## 5. 不加猜测型防护

- 不得为假设的竞态或卡顿新增状态机、门控、重试、延时或缓存。必须先有实机日志（`INKEYS_PPT_PERF` / `INKEYS_PPT_TIMING` / `INKEYS_PPTCOM_TRACE`）或可复现的测试，并在任务记录里写明证据。
- 每轮观察的 COM 往返次数（`ObserveBoundShow` + 描述符快速路径）不得增加，除非有实测理由。改动 diff 须列出增减的 `GetProperty`/`InvokeMethod` 次数。

## 6. 翻页链路（原生侧）

- 从按钮按下到 `View.Next/Previous`，只允许现有的几道门：工作区与场次核对、单次在途门控（`pptUiPageCommandOutstanding`）、工作区 epoch。不得新增"等页准备好/等描述符/等画布"再翻页的门控；墨迹错页靠 Pending 暂停写入来防，不靠拦翻页。
- 页面准备与等待状态只影响显示和落笔准入，不得改变翻页按钮的输入准入或已建立的按压。

## 7. COM 接口

- 只在接口末尾追加，或新增独立 GUID 的查询接口，不得改动既有 vtable 顺序。
- `CheckCOM()` 版本号何时更新目前没有政策（`com-contract.md:130-138`），本草案不替用户定，留待裁定。
