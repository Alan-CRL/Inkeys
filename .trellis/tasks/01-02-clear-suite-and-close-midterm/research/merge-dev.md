# 合并 dev 预演（2027-01-02，只读）

`403dbac1c`（21 个独有提交）与本地 `dev` `e7cdea1a7`（9 个独有提交），共同祖先 `06320f748`。`origin/dev` 是 `8c5783f57`，已包含在本地 `dev` 内。

## 冲突

只有 `.trellis/workspace/codex/index.md`（会话总数、行数、历史表）。两边条目都保留，行数按合并后的 `journal-3.md` 重算。预演中该文件自动合并，未见重复的会话编号，约 1547 行。

## 自动合并但要人工核对

- `Draw3.DrawingController.cpp`、`.cppm`、`Draw3.DwellCorrection.inl`：本分支加入长按后恢复跟随（`LeavePenModelClock`）和光标设置；`dev` 加入几何纠正耗时统计（`recordRecognitionCompute`）和等待时间口径。
- `.trellis/spec/native-desktop/draw3-integration.md`：两边说明都要在。

## 补齐测试

两边每个产品修复都已带测试。合并后还缺：

1. **测试清单**：`dev` 的 `f957d6238` 把通配符改为逐个列出，直接构建未列出的测试会报错。本分支新增的 `Tests/app/setting_owner_whiteboard.test.cpp` 要进入 `app.vcxproj`；运行器会在构建前对齐，结果要提交。`.filters` 若存在也要核对。
2. **交叉场景**：长按触发停留纠正后继续书写并抬笔。断言笔迹继续跟随，且几何纠正耗时恰好记一次，长按时间不计入抬笔延迟。
3. **停止路径**：若产品停止逻辑有改动，加用例验证低优先级识别线程在任务进行中也能及时停止。
4. **覆盖对照表**：两边改动后重新生成。

## 合并结果（2027-01-02）

- 合入 `e7cdea1a7`。唯一冲突为会话索引，两边条目都保留。3 个重叠的 Draw3 文件逐行比对，两边改动完整保留。
- 运行器自检 37 项通过；测试程序与主程序（`Test|x64`）构建通过；`setting_owner_whiteboard.test.cpp` 已登记。
- 全量 `0102-130601-0d7a`：269 通过、2 失败、2 个抢前台未跑。基线的 23 项失败修复 21 项，其中语言用例 20 项由 1.5 px 修复，`app/draw3-haptic-trace` 本次通过但根因未查；无新增失败。剩 `modeler/contact`、`modeler/thin-stroke`。
- 交叉场景加在 `app/draw3-idle-hold-hidden`。反向验证：重复登记耗时能抓到；撤掉跳过空档时，荧光笔与橡皮段能抓到，直线终点因原始输入兜底不受影响；撤掉 `LeavePenModelClock` 抓不到，该行由 `app/draw3-idle-model-gap` 覆盖。
