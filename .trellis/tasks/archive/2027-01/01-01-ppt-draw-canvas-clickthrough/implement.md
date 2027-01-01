# 实施步骤

1. 读 `native-session-ui3.md`、`com-contract.md`、`testing.md`。测试前把看板地址发给用户。
2. 提取判定函数，先保持原行为，`ppt/session` 通过。
3. 写用例：句柄为 0、失效、进程不符时允许墨迹；句柄有→无→有、无→有、A→B 时身份不变（已保存、未保存各一组）；页码不符、身份缺失、忙碌时拒绝；窗口关闭后迟到的 Active 缓存不能重开场次。确认前两组在改动前失败。
4. 墨迹判定去掉句柄条件，身份去掉 HWND 与 PID，用例转为通过。
5. 实测强制结束：只结束测试自己启动的放映进程，记录错误码和场次变化。据此完成结束检测，补 `pptcom/` 用例。
6. 加入原因日志。
7. 验证（互不依赖的并行跑）：
   - `py -3.13 Tests/run.py ppt/ bar/presentation-descriptor`
   - `py -3.13 Tests/run.py pptcom/`
   - `py -3.13 Tests/run.py --product --build-only`
   - 完成后跑 `--all`，与已知的 20 个 `setting/design-locale-*` 失败对照。
8. 重新构建 PptCOM 后同步 DLL/TLB，并核对 EXE 内嵌的是同一份。
9. 本机 WPS 12、PowerPoint 用临时文稿实测；构造无句柄构建或注入，验证书写、翻页、退出。
10. 更新两份规范中“HWND=0 只保留基础控制”和“页级墨迹仍验证非零窗口”的条目。
11. 出手动测试版给用户测 WPS 2013，再决定提交。

检查点：第 5 步若不能可靠识别强制结束，先停下汇报，不交付会挡住桌面的版本。
