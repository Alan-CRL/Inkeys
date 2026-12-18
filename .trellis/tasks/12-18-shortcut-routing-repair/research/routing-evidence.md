# 生产路径核查 · de924815

以下位置均相对仓库根目录。排查时把已观察的输入、已消费的按键、已提交的行动和画布实际执行次数分别记录。

- Inkeys/Inkeys/Input/KeyboardShortcuts.cpp:213–235 和 :275 的首次校准有桌面、前台与完整性检查，失败会重试。KeyboardShortcuts.Transport.h:184–247 优先过滤注入、未知按压与修饰键。不可用模拟按键代替首个物理下压测试。
- Inkeys/Inkeys/UI/Bar/Bar.Interaction.cpp:1612、:1689、:1932、:9326、:9395、:9832 涉及白板指针分支、桌面提前收包、旧动作校验、分发、协程退出和共享工作线程。UI3.HostInput.cpp:231 在空批次仍尝试恢复主交互。不要据鼠标等待直接推断空闲不轮询。
- Inkeys/Inkeys/UI/UI3/UI3.HostInput.cpp:389 调用 InteractionMailbox::Wake。UI3.Interaction.cppm:124 的 Wake 会持有 mutex_。KeyboardShortcuts.cpp:78 的 WakeService 也会加锁。低级钩子不能直接调用二者。
- Inkeys/IdtMain.cpp:4289、Window.cpp:1645、:1817、Window.Whiteboard.inl:289、Draw3.Product.cpp:494 是白板模板、HiMsg 绑定和 Draw3 转发路径。Inkeys/additional/HiMsg/HiMsg/HiMsg.hpp:611、:674、:843 定义按键分类、字段与回调转发。核对实际 HWND，不能从白板可见推定当前前台。
- .trellis/spec/native-desktop/draw3-integration.md:719 要求保留停止、故障、恢复、加载、场景与界面就绪约束，允许释放和回执继续。Draw3.Host.cpp:2533、:2550、:6323 的历史授权与 Draw3.DrawingController.cpp:32713 的实际执行都要保留，防止跨页错撤销。
- .trellis/spec/native-desktop/ui-pointer-session.md 第 3、4、6 节约束鼠标、触摸和取消。只取消匹配的活动手势，保留下次接触与已提交的动作。测试覆盖手势中、无手势、取消后立即新 Down 和白板重建。
- 仅修改本子任务的规划文件及父任务 children。当前没有足够的运行证据把特定门禁、管理员权限或窗口来源认定为唯一根因。
